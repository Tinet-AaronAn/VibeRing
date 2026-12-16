import Foundation

// Never infer ownership from a window title, an option label, or the current focus.
protocol Element: Equatable {
    var role: String? { get }
    var identifier: String? { get }
    var children: [Self]? { get }
    var value: String? { get }
    var title: String? { get }
    var enabledAndPressable: Bool { get }
}

struct Card: Encodable {
    let conversation_id: String
    let id: String
    let title: String
    let options: [String]
    let approval: Bool
}

struct Cards: Encodable {
    let type = "cards"
    let cards: [Card]
}

struct Ack: Encodable {
    let type = "ack"
    let id: String
    let message: String
}

struct Choice: Decodable {
    let type: String
    let id: String
    let index: Int
}

private func uuid(_ id: String?, prefix: String) -> String? {
    guard let id, id.hasPrefix(prefix) else { return nil }
    let raw = String(id.dropFirst(prefix.count))
    guard let uuid = UUID(uuidString: raw), uuid.uuidString.lowercased() == raw.lowercased(),
          raw != "00000000-0000-0000-0000-000000000000" else { return nil }
    return uuid.uuidString.lowercased()
}

private func readable(_ text: String, limit: Int, multiline: Bool) -> Bool {
    guard text.utf8.count <= limit, !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
          !text.contains("…"), !text.contains("...") else { return false }
    return text.unicodeScalars.allSatisfy {
        (multiline && $0 == "\n") ||
        (!CharacterSet.controlCharacters.contains($0) && !$0.properties.isDefaultIgnorableCodePoint)
    }
}

// Strict candidate contract only. No traversal of arbitrary web content or chat text.
struct Decision<E: Element>: Equatable {
    let pid: Int32
    let conversation: String
    let cardID: String
    let isRun: Bool
    let title: String
    let options: [String]
    let buttons: [E]
    private let path: [E]
    private let identifiers: [String]

    private static func unique(_ nodes: [E], prefixes: [String]) -> (E, String)? {
        var match: (E, String)?
        for node in nodes {
            // An unreadable sibling could be a second conversation or a second card.
            guard let id = node.identifier, !id.isEmpty else { return nil }
            if prefixes.contains(where: { id.hasPrefix($0) }) {
                guard match == nil else { return nil }
                match = (node, id)
            }
        }
        return match
    }

    init?(window: E, pid: Int32) {
        guard window.role == "AXWindow", let roots = window.children,
              let (group, groupID) = Self.unique(roots, prefixes: ["cursor.conversation:"]),
              group.role == "AXGroup", let conversation = uuid(groupID, prefix: "cursor.conversation:"),
              let contents = group.children,
              let (card, id) = Self.unique(contents, prefixes: ["cursor.run:", "cursor.ask:"]),
              card.role == "AXGroup", let parts = card.children, (3...9).contains(parts.count),
              let context = parts.first, context.role == "AXStaticText",
              context.identifier == "cursor.full-context", let text = context.value,
              readable(text, limit: 8192, multiline: true) else { return nil }
        let isRun = id.hasPrefix("cursor.run:")
        guard let cardID = uuid(id, prefix: isRun ? "cursor.run:" : "cursor.ask:") else { return nil }
        var labels = [String]()
        var ids = [String]()
        for button in parts.dropFirst() {
            guard button.role == "AXButton", button.enabledAndPressable,
                  let optionID = button.identifier, uuid(optionID, prefix: "cursor.option:") != nil,
                  !ids.contains(where: { $0.lowercased() == optionID.lowercased() }), let label = button.title,
                  readable(label, limit: 256, multiline: false),
                  label == label.trimmingCharacters(in: .whitespacesAndNewlines),
                  !labels.contains(label) else { return nil }
            ids.append(optionID)
            labels.append(label)
        }
        guard !isRun || labels == ["Run", "Skip"] else { return nil }
        self.pid = pid
        self.conversation = conversation
        self.cardID = cardID
        self.isRun = isRun
        title = text
        options = labels
        buttons = Array(parts.dropFirst())
        path = [window, group, card, context]
        identifiers = [groupID, id] + ids
    }

    static func == (lhs: Self, rhs: Self) -> Bool {
        // Swift String equality folds canonically equivalent Unicode. Commands must match bytes.
        lhs.pid == rhs.pid && lhs.path == rhs.path && lhs.buttons == rhs.buttons &&
        lhs.conversation == rhs.conversation && lhs.identifiers == rhs.identifiers &&
        lhs.title.utf8.elementsEqual(rhs.title.utf8) &&
        lhs.options.elementsEqual(rhs.options) { $0.utf8.elementsEqual($1.utf8) }
    }
}

// Called serially, including the final live read and the single AXPress attempt.
struct Session<E: Element> {
    let enabled: Bool
    private var pending: (id: String, decision: Decision<E>)?
    private var consumed = Set<String>()
    private var started = false

    init(enabled: Bool) { self.enabled = enabled }

    mutating func refresh(_ read: () -> Decision<E>?) -> Cards? {
        var next = enabled ? read() : nil
        if let card = next, consumed.contains(card.cardID) { next = nil }
        guard !started || next != pending?.decision else { return nil }
        started = true
        guard let next else {
            pending = nil
            return Cards(cards: [])
        }
        let id = UUID().uuidString.lowercased()
        pending = (id, next)
        return Cards(cards: [Card(conversation_id: next.conversation, id: id,
                                  title: next.title, options: next.options, approval: next.isRun)])
    }

    mutating func choose(_ choice: Choice, read: () -> Decision<E>?, press: (E) -> Bool,
                         revoke: (Cards) -> Void) -> Ack {
        func ack(_ message: String) -> Ack { Ack(id: choice.id, message: message) }
        guard enabled else { return ack("只读模式") }
        guard choice.type == "choose", let old = pending, old.id == choice.id else {
            return ack("卡片不存在或已失效")
        }
        guard old.decision.buttons.indices.contains(choice.index) else { return ack("选项无效") }
        pending = nil
        revoke(Cards(cards: []))
        guard let live = read(), live == old.decision else { return ack("无法确认原卡片，已撤销") }
        consumed.insert(live.cardID)
        return ack(press(live.buttons[choice.index]) ? "已发送按下请求" : "按下结果未确认，不会重试")
    }
}

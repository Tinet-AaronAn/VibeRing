import Foundation
import CryptoKit

// Only the private local pipe carries digests. The report contains no stable
// identifiers, task text, arbitrary button titles or executable actions.
struct SurveyIndex: Decodable {
    enum Kind: String, Codable { case conversation, generation }
    struct Entry: Decodable {
        let kind: Kind
        let slot: Int
        let digest: String
    }
    let salt: String
    let entries: [Entry]

    static func parse(_ data: Data) -> SurveyIndex? {
        func isHex(_ text: String, _ count: Int) -> Bool {
            text.utf8.count == count && text.allSatisfy(\.isHexDigit)
        }
        guard data.count <= 4096,
              let index = try? JSONDecoder().decode(Self.self, from: data),
              isHex(index.salt, 32), index.entries.count <= 10,
              index.entries.allSatisfy({ (1...5).contains($0.slot) && isHex($0.digest, 64) })
        else { return nil }
        return index
    }
}

final class SurveyMap: Encodable {
    struct Anchor: Encodable {
        let node: Int
        let uuidCount: Int
        let conversations: [Int]
        let generations: [Int]
    }
    struct Control: Encodable {
        let kind: String
        let path: [Int]
        let pressable: Bool
    }
    private enum CodingKeys: String, CodingKey {
        case indexedConversations, indexedGenerations, anchors, controls, clipped
    }
    private let index: SurveyIndex
    var sharedSlots: [Int] {
        let conversations = index.entries.filter { $0.kind == .conversation }
        return Set(conversations.compactMap { entry in
            index.entries.contains {
                $0.kind == .generation && $0.slot == entry.slot && $0.digest == entry.digest
            } ? entry.slot : nil
        }).sorted()
    }
    let indexedConversations: Int
    let indexedGenerations: Int
    private(set) var anchors: [Anchor] = []
    private(set) var controls: [Control] = []
    private(set) var clipped = false
    private static let uuid = try! NSRegularExpression(
        pattern: #"(?i)(?<![a-f0-9])[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12}(?![a-f0-9])"#)

    init(_ index: SurveyIndex) {
        self.index = index
        indexedConversations = index.entries.filter { $0.kind == .conversation }.count
        indexedGenerations = index.entries.filter { $0.kind == .generation }.count
    }

    func identify(_ identifiers: [String], node: Int) {
        var ids = Set<String>()
        for text in identifiers {
            guard text.utf8.count <= 1024 else { clipped = true; continue }
            for match in Self.uuid.matches(in: text, range: NSRange(text.startIndex..., in: text)) {
                if let range = Range(match.range, in: text) { ids.insert(text[range].lowercased()) }
            }
        }
        guard !ids.isEmpty else { return }
        guard anchors.count < 128 else { clipped = true; return }
        let hashes = Set(ids.map { id in
            SHA256.hash(data: Data((index.salt + id).utf8)).map { String(format: "%02x", $0) }.joined()
        })
        let hits = index.entries.filter { hashes.contains($0.digest) && (1...5).contains($0.slot) }
        anchors.append(Anchor(node: node, uuidCount: ids.count,
                              conversations: hits.filter { $0.kind == .conversation }.map(\.slot),
                              generations: hits.filter { $0.kind == .generation }.map(\.slot)))
    }

    func record(role: String, names: [String], path: [Int], pressable: @autoclosure () -> Bool) {
        // A label may live in a separate static child rather than the control.
        // Match only the two diagnostic markers and a small set of fixed actions.
        let markers = ["先测单选题", "先测命令确认"]
        let actions = ["跳过", "Skip", "提交", "Submit", "Run", "运行"]
        let label = markers.first { marker in
            names.contains { $0.utf8.count <= 96 && $0.contains(marker) }
        } ?? actions.first { names.contains($0) }
        guard label != nil || role == "AXRadioButton" || role == "AXRadioGroup" else { return }
        guard controls.count < 32 else { clipped = true; return }
        let kind = label.map { "\(role):\($0)" } ?? role
        controls.append(Control(kind: kind, path: path, pressable: pressable()))
    }
}

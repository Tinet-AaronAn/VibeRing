import Foundation

// A conversation UUID in a sidebar item, another tab or a neighbouring
// message is not proof of ownership of the composer.
struct ComposerSurvey: Encodable {
    struct Control: Encodable {
        let path: [Int]
        let role: String
        let writable: Bool
        let empty: Bool
        let pressable: Bool
    }
    struct Match: Encodable, Equatable {
        let slot: Int
        let ancestor: Int
        let input: Int
        let button: Int
    }
    let mapping: SurveyMap
    var nodes = 0
    var webAreas = 0
    var incomplete = false
    var inputs: [Control] = []
    var buttons: [Control] = []
    var inputStates: [String] = []
    var taskControls: [Control] = []
    var matches: [Match] = []

    init(_ index: SurveyIndex) {
        mapping = SurveyMap(index)
    }

    static func isSend(_ labels: [String]) -> Bool {
        let allowed = ["Send", "Send message", "Send prompt", "发送", "发送消息", "发送提示",
                       "Steer", "引导", "Send (Enter)", "发送 (Enter)", "发送（Enter）"]
        let names = labels.filter { !$0.isEmpty }
        return !names.isEmpty && names.allSatisfy { allowed.contains($0) }
    }

    static func inputState(_ value: String?) -> String {
        guard let value else { return "missing" }
        if value.isEmpty { return "empty" }
        if value == "\n" { return "newline" }
        if value == "\u{200b}" { return "zeroWidth" }
        return "occupied"
    }

    // Never infer a target from a selected tab, a project name, or focus.
    // This is a read-only candidate, not permission to press the button.
    mutating func resolve(afterFill: Bool = false) {
        matches = []
        guard !incomplete, !mapping.clipped else { return }
        for anchor in mapping.anchors {
            guard anchor.uuidCount == 1, anchor.conversations.count == 1,
                  let slot = anchor.conversations.first else { continue }
            let fields = inputs.filter { $0.path.contains(anchor.node) }
            let actions = buttons.filter { $0.path.contains(anchor.node) }
            guard fields.count == 1, actions.count <= 1, let field = fields.first,
                  field.role == "AXTextArea", field.writable, afterFill ? !field.empty : field.empty,
                  let input = field.path.last else { continue }
            // While running, Cursor shows Stop in place of Send until the
            // composer has content. Never press that original control.
            let button = actions.first?.path.last ?? 0
            if afterFill {
                guard let action = actions.first, action.pressable, button > input,
                      let group = field.path.firstIndex(of: anchor.node),
                      field.path.count > group + 2, action.path.count > group + 2,
                      field.path[group + 1] == action.path[group + 1] else { continue }
            }
            let path = Set(field.path + (actions.first?.path ?? []))
            guard mapping.anchors.filter({ path.contains($0.node) }).allSatisfy({
                $0.uuidCount == 1 && $0.conversations == [slot]
            }) else { continue }
            matches.append(Match(slot: slot, ancestor: anchor.node, input: input, button: button))
        }
        let candidates = matches
        matches = candidates.filter { match in
            candidates.filter { $0.slot == match.slot }.count == 1
        }
    }
}

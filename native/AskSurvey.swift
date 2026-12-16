import Foundation

// Evidence about a calibration question, never an input to the action adapter.
// In particular a selected answer in chat history is not a pending question.
final class AskSurvey {
    struct Node: Encodable {
        let id: Int
        let parent: Int?
        let role: String
        let markers: [String]
        let hasIdentifier: Bool
        let pressable: Bool
    }
    struct Report: Encodable {
        let result: String
        let slots: [Int]
        let sharedConversationAndGeneration: [Int]
        let commonAncestor: Int?
        let anchors: [SurveyMap.Anchor]
        let nodes: [Node]
        let clipped: Bool
    }

    private static let roles: Set<String> = [
        "AXWindow", "AXWebArea", "AXGroup", "AXStaticText", "AXButton", "AXRadioGroup",
        "AXRadioButton", "AXCheckBox", "AXTextField", "AXTextArea", "AXList", "AXRow",
        "AXLink", "AXHeading", "AXMenuItem", "AXCell", "AXPopUpButton"
    ]
    private var rows: [Node] = []
    private var paths: [[Int]] = []

    func record(role: String, path: [Int], fields: [(String, String?)],
                hasIdentifier: Bool, pressable: Bool) {
        guard let id = path.last else { return }
        var markers = [String]()
        for (field, value) in fields {
            guard ["title", "description", "label", "value"].contains(field),
                  let value, value.utf8.count <= 192 else { continue }
            let name = value.trimmingCharacters(in: .whitespacesAndNewlines)
            let tag: String
            switch name {
            case "Skip", "跳过": tag = "skip"
            case "Submit", "提交", "Continue", "继续": tag = "submit"
            case "其他", "其它", "Other": tag = "other"
            default:
                if name.contains("仅预览测试题") { tag = "preview" }
                else if name.contains("允许试答一题") { tag = "trial" }
                else if name.contains("下一次真机联调，手表可以做什么") { tag = "question" }
                else { continue }
            }
            markers.append("\(tag):\(field)")
        }
        rows.append(Node(id: id, parent: path.dropLast().last,
                         role: Self.roles.contains(role) ? role : "other", markers: markers,
                         hasIdentifier: hasIdentifier, pressable: pressable))
        paths.append(path)
    }

    func report(map: SurveyMap, complete: Bool) -> Report {
        let matched = map.anchors.filter { !$0.conversations.isEmpty }
        func hits(_ tag: String) -> [Int] {
            rows.indices.filter { i in rows[i].markers.contains { $0.hasPrefix(tag + ":") } }
        }
        let skips = hits("skip").filter { rows[$0].role == "AXButton" && rows[$0].pressable }
        let previews = hits("preview"), trials = hits("trial")
        let targets = skips + previews + trials
        var common = targets.first.map { paths[$0] } ?? []
        for i in targets.dropFirst() {
            common = Array(common.prefix(while: { paths[i].contains($0) }))
        }
        let owners = matched.filter { common.contains($0.node) }
        let slots = Set(owners.flatMap(\.conversations))
        let result: String
        if !complete || map.clipped { result = "incomplete" }
        else if skips.isEmpty { result = "no_open_skip" }
        else if skips.count != 1 { result = "multiple_skips" }
        else if previews.isEmpty || trials.isEmpty { result = "missing_options" }
        else if slots.count != 1 || owners.contains(where: { $0.uuidCount != 1 }) {
            result = "unclear_owner"
        } else { result = "sampled" }

        // Retain the paths and a small neighbourhood, including unlabelled
        // groups with AXPress. No node text or raw identifier leaves the scan.
        let focus = targets + hits("question")
        let spine = Set(focus.flatMap { paths[$0] })
        var selected = Set(rows.indices.filter { spine.contains(rows[$0].id) }.prefix(120))
        for i in focus.prefix(8) {
            for j in max(0, i - 24)..<min(rows.count, i + 25) where selected.count < 160 {
                selected.insert(j)
            }
        }
        let nodes = selected.sorted().map { rows[$0] }
        let kept = Set(nodes.map(\.id))
        return Report(result: result, slots: slots.sorted(),
                      sharedConversationAndGeneration: map.sharedSlots,
                      commonAncestor: common.last,
                      anchors: map.anchors.filter { kept.contains($0.node) },
                      nodes: nodes, clipped: map.clipped || !spine.isSubset(of: kept) || selected.count == 160)
    }
}

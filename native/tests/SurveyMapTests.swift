import Foundation

@main
struct SurveyMapTests {
    static func main() throws {
        let salt = String(repeating: "0", count: 32)
        let id = "b152836d-fc77-435b-b304-8f6d932ed3ad"
        // Python hashlib.sha256((salt + id).encode("ascii")).hexdigest()
        let digest = "30d3d352292bfce14f265bb05102af5b5074694ae0dbdcda1d93aa493f46761d"
        let json = """
        {"salt":"\(salt)","entries":[
            {"kind":"conversation","slot":2,"digest":"\(digest)"},
            {"kind":"generation","slot":3,"digest":"\(digest)"}
        ]}
        """
        let map = SurveyMap(SurveyIndex.parse(Data(json.utf8))!)
        precondition(SurveyIndex.parse(Data(json.replacingOccurrences(of: ":2", with: ":6").utf8)) == nil)
        precondition(SurveyIndex.parse(Data((json + String(repeating: " ", count: 4096)).utf8)) == nil)
        map.identify(["text:\(id.uppercased())", id], node: 12)
        map.identify([UUID().uuidString], node: 19)
        map.identify(["private"], node: 21)
        precondition(map.anchors.count == 2 && map.anchors[0].uuidCount == 1)
        precondition(map.anchors[0].conversations == [2] && map.anchors[0].generations == [3])
        precondition(map.anchors[1].conversations.isEmpty && map.anchors[1].generations.isEmpty)
        map.record(role: "AXButton", names: ["private"], path: [1, 12, 13], pressable: true)
        map.record(role: "AXRadioButton", names: ["private"], path: [1, 12, 14], pressable: true)
        map.record(role: "AXStaticText", names: ["1 先测单选题 private"], path: [1, 12, 14, 15], pressable: false)
        map.record(role: "AXButton", names: ["跳过"], path: [1, 19, 22], pressable: true)
        precondition(map.controls.count == 3 && map.controls[1].kind == "AXStaticText:先测单选题")
        precondition(map.controls[0].path[1] != map.controls[2].path[1])
        let output = String(decoding: try JSONEncoder().encode(map), as: UTF8.self)
        for secret in [id, id.uppercased(), salt, digest, "private"] {
            precondition(!output.contains(secret))
        }
        let shared = SurveyMap(SurveyIndex.parse(Data(json.replacingOccurrences(of: ":3", with: ":2").utf8))!)
        shared.identify([id], node: 462)
        precondition(ComposerSurvey.isSend(["发送", "Send message"]))
        precondition(ComposerSurvey.isSend(["", "引导"]))
        precondition(ComposerSurvey.inputState("\n") == "newline")
        precondition(ComposerSurvey.inputState("草稿\n") == "occupied")
        for labels in [[], [""], ["Run"], ["停止生成"], ["确认"], ["发送", "Approve"], ["Send to terminal"]] {
            precondition(!ComposerSurvey.isSend(labels))
        }
        var composer = ComposerSurvey(SurveyIndex.parse(Data(json.utf8))!)
        composer.inputs = [.init(path: [1, 8, 9], role: "AXTextArea", writable: true,
                                 empty: true, pressable: false)]
        composer.buttons = [.init(path: [1, 8, 10], role: "AXButton", writable: false,
                                  empty: false, pressable: false)]
        composer.mapping.identify([id], node: 2) // sidebar only
        composer.resolve()
        precondition(composer.matches.isEmpty)
        composer.mapping.identify([id], node: 8)
        composer.resolve()
        precondition(composer.matches == [.init(slot: 2, ancestor: 8, input: 9, button: 10)])
        var live = composer
        live.buttons = []
        live.resolve()
        precondition(live.matches.first?.button == 0)  // Stop isn't a send button.
        live.inputs = [.init(path: [1, 8, 9, 10], role: "AXTextArea", writable: true,
                             empty: false, pressable: false)]
        live.resolve()
        precondition(live.matches.isEmpty)  // don't overwrite a draft
        live.resolve(afterFill: true)
        precondition(live.matches.isEmpty)
        live.buttons = [.init(path: [1, 8, 9, 11], role: "AXButton", writable: false,
                              empty: false, pressable: true)]
        live.resolve(afterFill: true)
        precondition(live.matches.first?.button == 11)
        live.buttons = [.init(path: [1, 8, 12, 13], role: "AXButton", writable: false,
                              empty: false, pressable: true)]
        live.resolve(afterFill: true)
        precondition(live.matches.isEmpty)
        let calibration = String(decoding: try JSONEncoder().encode(composer), as: UTF8.self)
        for secret in [id, salt, digest] { precondition(!calibration.contains(secret)) }
        var duplicate = composer
        duplicate.inputs.append(composer.inputs[0])
        duplicate.resolve()
        precondition(duplicate.matches.isEmpty)
        var partial = composer
        partial.incomplete = true
        partial.resolve()
        precondition(partial.matches.isEmpty)
        composer.mapping.identify([UUID().uuidString], node: 10)
        composer.resolve()
        precondition(composer.matches.isEmpty)
        let ask = AskSurvey()
        // The observed transcript had a static answer and unrelated radio controls.
        ask.record(role: "AXStaticText", path: [1, 456, 462, 490], fields: [("value", "仅预览测试题")],
                   hasIdentifier: false, pressable: false)
        ask.record(role: "AXRadioButton", path: [1, 594, 599], fields: [("title", "private")],
                   hasIdentifier: true, pressable: true)
        precondition(ask.report(map: shared, complete: true).result == "no_open_skip")
        ask.record(role: "AXButton", path: [1, 456, 462, 491], fields: [("title", "跳过")],
                   hasIdentifier: false, pressable: true)
        precondition(ask.report(map: shared, complete: true).result == "missing_options")
        ask.record(role: "AXGroup", path: [1, 456, 462, 492], fields: [("description", "允许试答一题 private")],
                   hasIdentifier: false, pressable: true)
        let report = ask.report(map: shared, complete: true)
        precondition(report.commonAncestor == 462 && report.slots == [2])
        precondition(report.sharedConversationAndGeneration == [2])
        precondition(ask.report(map: shared, complete: false).result == "incomplete")
        let encoded = String(decoding: try JSONEncoder().encode(report), as: UTF8.self)
        for secret in [id, salt, digest, "private"] { precondition(!encoded.contains(secret)) }
        ask.record(role: "AXButton", path: [1, 594, 600], fields: [("title", "Skip")],
                   hasIdentifier: false, pressable: true)
        precondition(ask.report(map: shared, complete: true).result == "multiple_skips")
        print("只读关联与脱敏测试通过")
    }
}

import AppKit
import ApplicationServices

private func output<T: Encodable>(_ value: T) {
    guard var data = try? JSONEncoder().encode(value) else { exit(1) }
    data.append(10)
    FileHandle.standardOutput.write(data)
}

private struct Scan {
    var report: ComposerSurvey
    let pid: pid_t
    var elements = [Int: NativeElement]()
    let deadline = ProcessInfo.processInfo.systemUptime + 10

    mutating func visit(_ ref: AXUIElement, parents: [Int], inWebArea: Bool) {
        var owner: pid_t = 0
        guard report.nodes < 5000, parents.count < 80,
              ProcessInfo.processInfo.systemUptime < deadline,
              AXUIElementGetPid(ref, &owner) == .success, owner == pid else {
            report.incomplete = true
            return
        }
        let element = NativeElement(ref: ref, pid: pid)
        guard let role = element.role else { report.incomplete = true; return }
        report.nodes += 1
        elements[report.nodes] = element
        let path = parents + [report.nodes]
        if role == "AXWebArea" { report.webAreas += 1 }
        let web = inWebArea || role == "AXWebArea"
        if web {
            let ids = [element.identifier, element.attribute("AXDOMIdentifier") as? String]
            report.mapping.identify(ids.compactMap { $0 }, node: report.nodes)
            if let anchor = report.mapping.anchors.last, anchor.node == report.nodes,
               !anchor.conversations.isEmpty {
                let safeRoles = ["AXGroup", "AXRadioButton", "AXButton", "AXTextArea", "AXTextField",
                                 "AXLink", "AXStaticText", "AXRow", "AXTabGroup", "AXScrollArea"]
                report.taskControls.append(.init(path: path, role: safeRoles.contains(role) ? role : "other",
                                                 writable: false, empty: false,
                                                 pressable: element.enabledAndPressable))
            }
            if role == kAXTextAreaRole || role == kAXTextFieldRole {
                var settable = DarwinBoolean(false)
                let writable = AXUIElementIsAttributeSettable(ref, kAXValueAttribute as CFString,
                                                              &settable) == .success && settable.boolValue
                let state = ComposerSurvey.inputState(element.value)
                report.inputStates.append(state)
                report.inputs.append(.init(path: path, role: role, writable: writable,
                                           empty: state == "empty" || state == "newline", pressable: false))
            } else if role == kAXButtonRole {
                let names = [element.title, element.attribute(kAXDescriptionAttribute) as? String,
                             element.attribute("AXLabel") as? String].compactMap { $0 }
                if ComposerSurvey.isSend(names) {
                    report.buttons.append(.init(path: path, role: role, writable: false,
                                                empty: false, pressable: element.enabledAndPressable))
                }
            }
        }
        var raw: CFTypeRef?
        let result = AXUIElementCopyAttributeValue(ref, kAXChildrenAttribute as CFString, &raw)
        if result == .noValue || result == .attributeUnsupported { return }
        guard result == .success, let children = raw as? [AXUIElement] else {
            report.incomplete = true
            return
        }
        for child in children {
            visit(child, parents: path, inWebArea: web)
            if report.incomplete { break }
        }
    }
}

private func inspect(_ index: SurveyIndex, delivery: Delivery? = nil) {
    func result(_ code: String) { output(["result": code]) }
    func fail(_ message: String) {
        if delivery == nil { output(["error": message]) } else { result("editor") }
    }
    let apps = runningEditors()
    guard apps.count == 1, let editor = apps.first, signedEditor(editor.processIdentifier)
    else { return fail("未找到唯一可信的 Cursor") }
    let pid = editor.processIdentifier
    let app = NativeElement(ref: AXUIElementCreateApplication(pid), pid: pid)
    AXUIElementSetMessagingTimeout(app.ref, 0.3)
    func focusedWindow() -> AXUIElement? {
        // Read-only calibration may run from a terminal. A real delivery
        // always requires the verified editor itself to be frontmost.
        guard delivery == nil || NSWorkspace.shared.frontmostApplication?.processIdentifier == pid,
              let focused = app.attribute(kAXFocusedWindowAttribute),
              CFGetTypeID(focused) == AXUIElementGetTypeID() else { return nil }
        let ref = focused as! AXUIElement
        let window = NativeElement(ref: ref, pid: pid)
        guard window.attribute(kAXSubroleAttribute) as? String == kAXStandardWindowSubrole,
              window.attribute(kAXMinimizedAttribute) as? Bool == false else { return nil }
        return ref
    }
    guard let window = focusedWindow() else { return fail("请切到 Cursor 原会话") }
    if app.attribute("AXManualAccessibility") as? Bool != true {
        AXUIElementSetAttributeValue(app.ref, "AXManualAccessibility" as CFString, kCFBooleanTrue)
        RunLoop.current.run(until: Date().addingTimeInterval(1))
    }
    var scan = Scan(report: ComposerSurvey(index), pid: pid)
    scan.visit(window, parents: [], inWebArea: false)
    if scan.report.webAreas == 0 {
        RunLoop.current.run(until: Date().addingTimeInterval(1.25))
        scan = Scan(report: ComposerSurvey(index), pid: pid)
        scan.visit(window, parents: [], inWebArea: false)
    }
    guard let current = focusedWindow(), CFEqual(current, window)
    else { return fail("采样期间窗口已切换") }
    scan.report.resolve()
    guard let delivery else { return output(scan.report) }
    guard scan.report.matches.count == 1, let match = scan.report.matches.first,
          let input = scan.elements[match.input], let group = scan.elements[match.ancestor],
          group.role == kAXGroupRole,
          let field = scan.report.inputs.first(where: { $0.path.last == match.input })
    else { return result("target") }

    // Verify the same objects still belong to the same signed window and
    // conversation immediately before EACH mutation. Never synthesize keys.
    func attached(_ path: [Int], in tree: Scan) -> Bool {
        guard let start = path.firstIndex(where: { tree.elements[$0] == group }) else { return false }
        // Electron's outer window contains remote proxy layers whose AXParent
        // isn't the same object as the AXChildren traversal. Verify membership
        // through the actual window and the complete conversation subtree.
        guard let owner = group.attribute(kAXWindowAttribute), CFEqual(owner, window) else { return false }
        let branch = path[start...]
        for (parent, child) in zip(branch, branch.dropFirst()) {
            guard let a = tree.elements[parent], let b = tree.elements[child],
                  let actual = b.attribute(kAXParentAttribute), CFEqual(actual, a.ref) else { return false }
        }
        return true
    }
    func unchanged() -> Bool {
        guard let current = focusedWindow(), CFEqual(window, current),
              attached(field.path, in: scan), input.role == field.role
        else { return false }
        let map = SurveyMap(index)
        map.identify([group.identifier, group.attribute("AXDOMIdentifier") as? String].compactMap { $0 },
                     node: match.ancestor)
        return !map.clipped && map.anchors.first?.uuidCount == 1 &&
            map.anchors.first?.conversations == [match.slot] && AXIsProcessTrusted()
    }
    guard unchanged(), let text = delivery.reviewedText(), unchanged() else { return result("changed") }
    guard let original = input.value, original == "" || original == "\n" else { return result("busy") }
    func exactDraft() -> Bool {
        guard let value = input.value else { return false }
        return value.utf8.elementsEqual(text.utf8) ||
            (original == "\n" && value.utf8.elementsEqual((text + "\n").utf8))
    }
    guard AXUIElementSetAttributeValue(input.ref, kAXValueAttribute as CFString, text as CFString) == .success
    else { return result("write") }
    RunLoop.current.run(until: Date().addingTimeInterval(0.35))
    var filled = Scan(report: ComposerSurvey(index), pid: pid)
    filled.visit(window, parents: [], inWebArea: false)
    filled.report.resolve(afterFill: true)
    guard filled.report.matches.count == 1, let selected = filled.report.matches.first,
          filled.elements[selected.input] == input, filled.elements[selected.ancestor] == group,
          let button = filled.elements[selected.button],
          let action = filled.report.buttons.first(where: { $0.path.last == selected.button })
    else { return result("draft") }
    func canPress() -> Bool {
        unchanged() && attached(action.path, in: filled) && button.role == kAXButtonRole &&
        ComposerSurvey.isSend([button.title, button.attribute(kAXDescriptionAttribute) as? String,
                               button.attribute("AXLabel") as? String].compactMap { $0 }) &&
        button.enabledAndPressable && exactDraft()
    }
    guard canPress(), delivery.permitPress(), canPress()
    else { return result("draft") }
    result(button.press() ? "pressed" : "uncertain")
}

@main
struct VibeRingSend {
    static func main() {
        switch Array(CommandLine.arguments.dropFirst()) {
        case ["--authorize"]:
            let key = kAXTrustedCheckOptionPrompt.takeUnretainedValue() as String
            output(["ready": AXIsProcessTrustedWithOptions([key: true] as CFDictionary)])
        case ["--check"]:
            output(["ready": AXIsProcessTrusted()])
        case ["--deliver"]:
            guard AXIsProcessTrusted() else { return output(["result": "permission"]) }
            guard let delivery = Delivery(readLine()), let index = delivery.target()
            else { return output(["result": "changed"]) }
            inspect(index, delivery: delivery)
        case ["--survey"]:
            guard AXIsProcessTrusted() else { return output(["error": "VibeRing Send 尚未授权"]) }
            guard let line = readLine(), let index = SurveyIndex.parse(Data(line.utf8))
            else { return output(["error": "缺少有效的任务索引"]) }
            inspect(index)
        default:
            output(["error": "参数无效"])
        }
    }
}

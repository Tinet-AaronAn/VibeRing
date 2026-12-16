import AppKit
import ApplicationServices

// Diagnostic only: never export arbitrary identifiers, text, AX values or titles.
// This works independently of the unverified strict decision matcher.
struct Survey: Encodable {
    struct Candidate: Encodable {
        let window: Int
        let label: String
        let pressable: Bool
        let path: [String]
        let idDepths: [Int]
        let uuidDepths: [Int]
    }

    let ax_trusted = AXIsProcessTrusted()
    var windows = 0
    var visited = 0
    var truncated = false
    var candidates: [Candidate] = []
    var webAreas = 0
    var buttons = 0
    var radioButtons = 0
    var windowButtons = 0
    var otherProcess = 0
    var unreadable = 0
    var groups = 0
    var staticTexts = 0
    var frontmost: Bool?
    var focusedRole: String?
    var electron: String?
    var mapping: SurveyMap?
    private static let labels = ["Run", "Skip", "Reject", "Allow", "Deny", "Run tool", "Submit",
                                 "运行", "跳过", "拒绝", "允许", "提交", "运行工具",
                                 "继续只读检查", "暂时停止检查"]

    private static func safeRole(_ role: String?) -> String {
        guard let role, role.range(of: "^AX[A-Za-z]{1,30}$", options: .regularExpression) != nil
        else { return "other" }
        return role
    }

    init(enableElectron: Bool = false, waitForEditor: Bool = false, index: SurveyIndex? = nil,
         ask: AskSurvey? = nil) {
        guard ax_trusted else { return }
        mapping = index.map(SurveyMap.init)
        let editors = runningEditors().filter { signedEditor($0.processIdentifier) }
        if enableElectron && editors.count != 1 {
            electron = "no_unique_editor"
            return
        }
        for app in editors {
            let pid = app.processIdentifier
            let root = AXUIElementCreateApplication(pid)
            AXUIElementSetMessagingTimeout(root, 0.25)
            let element = NativeElement(ref: root, pid: pid)
            if waitForEditor {
                let deadline = Date().addingTimeInterval(15)
                while NSWorkspace.shared.frontmostApplication?.processIdentifier != pid && Date() < deadline {
                    RunLoop.current.run(until: Date().addingTimeInterval(0.1))
                }
                guard NSWorkspace.shared.frontmostApplication?.processIdentifier == pid else {
                    frontmost = false
                    return
                }
            }
            if enableElectron {
                let key = "AXManualAccessibility"
                if element.attribute(key) as? Bool == true {
                    electron = "already_enabled"
                } else {
                    let result = AXUIElementSetAttributeValue(root, key as CFString, kCFBooleanTrue)
                    electron = result == .success ? "requested" : "failed:\(result.rawValue)"
                    if result == .success {
                        // Electron builds the renderer tree asynchronously.
                        RunLoop.current.run(until: Date().addingTimeInterval(1))
                    }
                }
            }
            if waitForEditor {
                RunLoop.current.run(until: Date().addingTimeInterval(1))
                frontmost = NSWorkspace.shared.frontmostApplication?.processIdentifier == pid
                guard frontmost == true else { return }
                if let focused = element.attribute(kAXFocusedUIElementAttribute),
                   CFGetTypeID(focused) == AXUIElementGetTypeID() {
                    let ref = focused as! AXUIElement
                    var owner: pid_t = 0
                    if AXUIElementGetPid(ref, &owner) == .success, owner == pid {
                        focusedRole = Self.safeRole(NativeElement(ref: ref, pid: pid).role)
                    }
                }
            }
            guard let list = element.attribute(kAXWindowsAttribute) as? [AXUIElement] else { continue }
            for window in list {
                windows += 1
                visit(window, pid: pid, path: [], ids: [], uuids: [], nodes: [], ask: ask)
            }
            if waitForEditor {
                frontmost = NSWorkspace.shared.frontmostApplication?.processIdentifier == pid
            }
        }
    }

    private mutating func visit(_ ref: AXUIElement, pid: pid_t, path: [String],
                                ids: [Int], uuids: [Int], nodes: [Int], ask: AskSurvey?) {
        guard visited < 4000, path.count < 60 else { truncated = true; return }
        var owner: pid_t = 0
        guard AXUIElementGetPid(ref, &owner) == .success else { unreadable += 1; return }
        guard owner == pid else { otherProcess += 1; return }
        visited += 1
        let node = NativeElement(ref: ref, pid: pid)
        let role = node.role ?? ""
        let trail = path + [Self.safeRole(role)]
        if role == "AXWebArea" { webAreas += 1 }
        if role == kAXGroupRole { groups += 1 }
        if role == kAXStaticTextRole { staticTexts += 1 }
        if role == kAXButtonRole {
            buttons += 1
            if let subrole = node.attribute(kAXSubroleAttribute) as? String,
               ["AXCloseButton", "AXMinimizeButton", "AXZoomButton", "AXFullScreenButton"].contains(subrole) {
                windowButtons += 1
            }
        }
        if role == kAXRadioButtonRole { radioButtons += 1 }
        let identifiers = [node.identifier, node.attribute("AXDOMIdentifier") as? String]
            .compactMap { $0 }.filter { !$0.isEmpty }
        let nodePath = mapping == nil ? [] : nodes + [visited]
        mapping?.identify(identifiers, node: visited)
        let hasUUID = identifiers.contains {
            $0.range(of: "[a-fA-F0-9]{8}(-[a-fA-F0-9]{4}){3}-[a-fA-F0-9]{12}", options: .regularExpression) != nil
        }
        let levels = identifiers.isEmpty ? ids : ids + [path.count]
        let uuidLevels = hasUUID ? uuids + [path.count] : uuids
        if let ask {
            let fields: [(String, String?)] = [
                ("title", node.title),
                ("description", node.attribute(kAXDescriptionAttribute) as? String),
                ("label", node.attribute("AXLabel") as? String),
                ("value", role == kAXStaticTextRole ? node.value : nil)
            ]
            ask.record(role: role, path: nodePath, fields: fields,
                       hasIdentifier: !identifiers.isEmpty, pressable: node.enabledAndPressable)
        } else if role == kAXButtonRole || role == kAXRadioButtonRole || role == kAXCheckBoxRole {
            let names = [node.title, node.attribute(kAXDescriptionAttribute) as? String,
                         node.attribute("AXLabel") as? String].compactMap { $0 }
            mapping?.record(role: role, names: names, path: nodePath, pressable: node.enabledAndPressable)
            if mapping == nil, let label = Self.labels.first(where: { names.contains($0) }) {
                candidates.append(Candidate(window: windows, label: label, pressable: node.enabledAndPressable,
                                            path: trail, idDepths: levels, uuidDepths: uuidLevels))
            }
        } else if mapping != nil && (role == kAXRadioGroupRole || role == kAXStaticTextRole) {
            mapping?.record(role: role, names: [node.value, node.title].compactMap { $0 },
                            path: nodePath, pressable: false)
        }
        var raw: CFTypeRef?
        let status = AXUIElementCopyAttributeValue(ref, kAXChildrenAttribute as CFString, &raw)
        if status == .noValue || status == .attributeUnsupported { return }
        guard status == .success, let children = raw as? [AXUIElement] else {
            unreadable += 1
            return
        }
        for child in children {
            if visited >= 4000 { truncated = true; break }
            visit(child, pid: pid, path: trail, ids: levels, uuids: uuidLevels, nodes: nodePath, ask: ask)
        }
    }
}

import AppKit
import ApplicationServices
import Security

private let cursorID = "com.todesktop.230313mzl4w4u92"
private let editorNames = ["Cursor", "Grok Build", "GrokBuild"]

func runningEditors() -> [NSRunningApplication] {
    NSWorkspace.shared.runningApplications.filter {
        !$0.isTerminated && $0.activationPolicy == .regular &&
        ($0.bundleIdentifier == cursorID || editorNames.contains($0.localizedName ?? ""))
    }
}

func signedEditor(_ pid: pid_t) -> Bool {
    let rule = "anchor apple generic and identifier \"\(cursorID)\" and certificate leaf[subject.OU] = \"VDXQ22DGB9\""
    let attributes = [kSecGuestAttributePid as String: NSNumber(value: pid)] as CFDictionary
    var requirement: SecRequirement?
    var guest: SecCode?
    let flags = SecCSFlags(rawValue: 0)
    guard SecRequirementCreateWithString(rule as CFString, flags, &requirement) == errSecSuccess,
          let requirement, SecCodeCopyGuestWithAttributes(nil, attributes, flags, &guest) == errSecSuccess,
          let guest else { return false }
    return SecCodeCheckValidity(guest, flags, requirement) == errSecSuccess
}

struct Probe: Encodable {
    struct App: Encodable {
        let name: String
        let bundle_id: String
        let version: String
        let running: Bool
        let signature_verified: Bool
    }
    let ax_trusted: Bool
    let apps: [App]
    let candidate_found: Bool

    init() {
        ax_trusted = AXIsProcessTrusted()
        let active = runningEditors()
        var urls = Set(NSWorkspace.shared.urlsForApplications(withBundleIdentifier: cursorID))
        for folder in FileManager.default.urls(for: .applicationDirectory, in: [.localDomainMask, .userDomainMask]) {
            for name in editorNames {
                let url = folder.appendingPathComponent(name + ".app", isDirectory: true)
                if Bundle(url: url) != nil { urls.insert(url) }
            }
        }
        urls.formUnion(active.compactMap(\.bundleURL))
        apps = Set(urls.map { $0.standardizedFileURL.resolvingSymlinksInPath() }).compactMap { url -> App? in
            guard let bundle = Bundle(url: url) else { return nil }
            let process = active.first { $0.bundleURL?.standardizedFileURL.resolvingSymlinksInPath() == url }
            let name = process?.localizedName ?? bundle.infoDictionary?["CFBundleName"] as? String ?? ""
            let version = bundle.infoDictionary?["CFBundleShortVersionString"] as? String ?? ""
            return App(name: editorNames.contains(name) ? name : "Cursor",
                       bundle_id: bundle.bundleIdentifier == cursorID ? cursorID : "unknown",
                       version: version.range(of: #"^[0-9.]{1,32}$"#, options: .regularExpression) != nil ? version : "unknown",
                       running: process != nil,
                       signature_verified: process.map { signedEditor($0.processIdentifier) } ?? false)
        }.sorted { $0.name < $1.name }
        candidate_found = ax_trusted && liveDecision() != nil
    }
}

struct NativeElement: Element {
    let ref: AXUIElement
    let pid: pid_t

    static func == (lhs: Self, rhs: Self) -> Bool {
        lhs.pid == rhs.pid && CFEqual(lhs.ref, rhs.ref)
    }

    func attribute(_ key: String) -> CFTypeRef? {
        var result: CFTypeRef?
        guard AXUIElementCopyAttributeValue(ref, key as CFString, &result) == .success else { return nil }
        return result
    }

    var role: String? { attribute(kAXRoleAttribute) as? String }
    var identifier: String? { attribute(kAXIdentifierAttribute) as? String }
    var value: String? { attribute(kAXValueAttribute) as? String }
    var title: String? { attribute(kAXTitleAttribute) as? String }

    func elements(_ key: String) -> [Self]? {
        guard let array = attribute(key) as? [AXUIElement], array.count <= 128 else { return nil }
        var result: [Self] = []
        for child in array {
            var owner: pid_t = 0
            guard AXUIElementGetPid(child, &owner) == .success, owner == pid else { return nil }
            let element = Self(ref: child, pid: pid)
            guard let parent = element.attribute(kAXParentAttribute), CFEqual(parent, ref),
                  !result.contains(element) else { return nil }
            result.append(element)
        }
        return result
    }

    var children: [Self]? { elements(kAXChildrenAttribute) }

    var enabledAndPressable: Bool {
        var actions: CFArray?
        return attribute(kAXEnabledAttribute) as? Bool == true &&
            AXUIElementCopyActionNames(ref, &actions) == .success &&
            (actions as? [String])?.contains(kAXPressAction) == true
    }

    func press() -> Bool {
        guard AXIsProcessTrusted(), NSWorkspace.shared.frontmostApplication?.processIdentifier == pid,
              enabledAndPressable else { return false }
        return AXUIElementPerformAction(ref, kAXPressAction as CFString) == .success
    }
}

func liveDecision() -> Decision<NativeElement>? {
    guard AXIsProcessTrusted() else { return nil }
    let editors = runningEditors()
    guard editors.count == 1, let editor = editors.first, editor.bundleIdentifier == cursorID,
          editor.isActive, !editor.isHidden, signedEditor(editor.processIdentifier) else { return nil }
    let pid = editor.processIdentifier
    let app = NativeElement(ref: AXUIElementCreateApplication(pid), pid: pid)
    guard let windows = app.elements(kAXWindowsAttribute), windows.count == 1,
          let window = windows.first,
          window.attribute(kAXSubroleAttribute) as? String == kAXStandardWindowSubrole,
          window.attribute(kAXMinimizedAttribute) as? Bool == false,
          let focused = app.attribute(kAXFocusedWindowAttribute), CFEqual(focused, window.ref),
          let decision = Decision(window: window, pid: pid),
          let stillFocused = app.attribute(kAXFocusedWindowAttribute), CFEqual(stillFocused, window.ref),
          NSWorkspace.shared.frontmostApplication?.processIdentifier == pid else { return nil }
    return decision
}

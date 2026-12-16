import Foundation
import Darwin

private func emit<T: Encodable>(_ value: T) {
    do {
        var bytes = try JSONEncoder().encode(value)
        bytes.append(10)
        try FileHandle.standardOutput.write(contentsOf: bytes)
    } catch {
        exit(1)
    }
}

private final class Watch {
    private var session: Session<NativeElement>

    init(enabled: Bool) { session = Session(enabled: enabled) }

    func refresh() {
        if let snapshot = session.refresh(liveDecision) { emit(snapshot) }
    }

    func handle(_ data: Data) {
        guard let choice = try? JSONDecoder().decode(Choice.self, from: data),
              choice.type == "choose", !choice.id.isEmpty, choice.id.utf8.count <= 128,
              choice.id.utf8.allSatisfy({ (33...126).contains($0) }) else {
            emit(Ack(id: "", message: "请求无效"))
            return
        }
        emit(session.choose(choice, read: liveDecision, press: { $0.press() }, revoke: emit))
    }
}

private func watch(enabled: Bool) -> Never {
    let watcher = Watch(enabled: enabled)
    watcher.refresh()
    Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { _ in watcher.refresh() }
    // Never let partial or oversized input block snapshot revocation on the main run loop.
    DispatchQueue.global().async {
        var line = Data()
        var buffer = [UInt8](repeating: 0, count: 4096)
        while true {
            let count = read(STDIN_FILENO, &buffer, buffer.count)
            if count < 0 && errno == EINTR { continue }
            guard count > 0 else { exit(count == 0 ? 0 : 1) }
            for byte in buffer.prefix(count) {
                if byte == 10 {
                    let request = line.count <= 4096 ? line : Data()
                    DispatchQueue.main.sync { watcher.handle(request) }
                    line.removeAll(keepingCapacity: true)
                } else if line.count <= 4096 {
                    line.append(byte)
                }
            }
        }
    }
    RunLoop.main.run()
    exit(1)
}

private func sampleQuestion(_ index: SurveyIndex) {
    // A slow Electron renderer may expose the transcript before the pending UI.
    // Never combine nodes from different scans or wait again for a lost focus.
    for attempt in 1...3 {
        let ask = AskSurvey()
        let survey = Survey(enableElectron: true, waitForEditor: true, index: index, ask: ask)
        guard survey.ax_trusted else { emit(["result": "not_trusted"]); return }
        guard survey.frontmost == true, let map = survey.mapping else {
            emit(["result": "not_frontmost"]); return
        }
        let report = ask.report(map: map, complete: survey.windows == 1 && !survey.truncated &&
                                survey.otherProcess == 0 && survey.unreadable == 0)
        if attempt == 3 || !["no_open_skip", "missing_options"].contains(report.result) {
            emit(report)
            return
        }
    }
}

switch Array(CommandLine.arguments.dropFirst()) {
case ["probe"]: emit(Probe())
case ["survey"]: emit(Survey())
case ["survey", "--enable-electron"]: emit(Survey(enableElectron: true))
case ["survey", "--enable-electron", "--wait-for-editor"]:
    emit(Survey(enableElectron: true, waitForEditor: true))
case ["survey-map"], ["survey-ask"]:
    let data = FileHandle.standardInput.readData(ofLength: 4097)
    guard let index = SurveyIndex.parse(data) else { exit(64) }
    if CommandLine.arguments[1] == "survey-ask" { sampleQuestion(index) }
    else { emit(Survey(enableElectron: true, waitForEditor: true, index: index)) }
case ["watch"]: watch(enabled: false)
case ["watch", "--enable-actions"]: watch(enabled: true)
default:
    FileHandle.standardError.write(Data("usage: vibering-ax probe | survey [--enable-electron [--wait-for-editor]] | survey-map | survey-ask | watch [--enable-actions]\n".utf8))
    exit(64)
}

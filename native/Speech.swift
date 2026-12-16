import AVFoundation
import Foundation
import Speech

// One invocation per utterance. The watchdog must also cover a blocked stdin
// or framework call, so it runs independently of the main queue.
private let watchdog = DispatchSource.makeTimerSource(queue: .global())
private let outputLock = NSLock()

private func reply(_ object: [String: Any]) -> Never {
    outputLock.lock() // Only the first result (including a timeout) may write.
    guard let data = try? JSONSerialization.data(withJSONObject: object) else {
        print(#"{"error":"输出编码失败"}"#)
        exit(1)
    }
    print(String(decoding: data, as: UTF8.self))
    exit(object["error"] == nil ? 0 : 1)
}

private func fail(_ message: String) -> Never {
    reply(["error": message])
}

private func requirePermission(_ status: SFSpeechRecognizerAuthorizationStatus) {
    switch status {
    case .authorized: break
    case .notDetermined: fail("请在项目目录运行 make voice-authorize 授权")
    case .denied: fail("请在系统设置中允许语音识别")
    case .restricted: fail("系统限制了语音识别")
    @unknown default: fail("无法确定语音识别权限")
    }
}

private func localRecognizer(_ status: SFSpeechRecognizerAuthorizationStatus) -> SFSpeechRecognizer {
    requirePermission(status)
    // Speech may silently substitute the system dictation locale.
    guard let recognizer = SFSpeechRecognizer(locale: Locale(identifier: "zh-CN")),
          ["zh_CN", "zh_Hans_CN"].contains(recognizer.locale.identifier.replacingOccurrences(of: "-", with: "_")),
          recognizer.supportsOnDeviceRecognition else {
        fail("本机不支持简体中文离线识别")
    }
    guard recognizer.isAvailable else { fail("本机语音识别暂不可用") }
    return recognizer
}

private func check(_ status: SFSpeechRecognizerAuthorizationStatus) -> Never {
    _ = localRecognizer(status)
    reply(["ready": true])
}

private func readPCM() -> AVAudioPCMBuffer {
    let rate = 16_000
    let limit = rate * MemoryLayout<Int16>.size * 15
    var pcm = Data()
    do {
        // Read at most one byte beyond the limit, even if stdin never closes.
        while let chunk = try FileHandle.standardInput.read(upToCount: limit + 1 - pcm.count),
              !chunk.isEmpty {
            pcm.append(chunk)
            guard pcm.count <= limit else { fail("音频超过15秒") }
        }
    } catch {
        fail("读取音频失败")
    }
    guard !pcm.isEmpty else { fail("音频为空") }
    guard pcm.count.isMultiple(of: 2) else { fail("音频采样不完整") }

    // Both supported Mac architectures use little-endian Int16.
    let frames = AVAudioFrameCount(pcm.count / 2)
    guard let format = AVAudioFormat(commonFormat: .pcmFormatInt16, sampleRate: Double(rate),
                                     channels: 1, interleaved: false),
          let buffer = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: frames),
          let samples = buffer.int16ChannelData?[0] else {
        fail("无法创建音频缓冲区")
    }
    buffer.frameLength = frames
    pcm.copyBytes(to: UnsafeMutableRawBufferPointer(start: samples, count: pcm.count))
    return buffer
}

private func transcribe() -> Never {
    watchdog.schedule(deadline: .now() + 20)
    let buffer = readPCM()

    // Check permission after waiting for EOF. Never fall back to network recognition.
    watchdog.schedule(deadline: .now() + 20)
    let recognizer = localRecognizer(SFSpeechRecognizer.authorizationStatus())
    let request = SFSpeechAudioBufferRecognitionRequest()
    request.requiresOnDeviceRecognition = true
    request.shouldReportPartialResults = false
    request.taskHint = .dictation
    let task = recognizer.recognitionTask(with: request) { result, error in
        if let error = error as NSError? {
            switch (error.domain, error.code) {
            case ("kLSRErrorDomain", 102): fail("未安装简体中文离线语音包")
            case ("kLSRErrorDomain", 201): fail("系统听写已停用")
            case ("kAFAssistantErrorDomain", 1110): fail("未识别到语音")
            default: fail("本机语音识别失败")
            }
        }
        guard let result, result.isFinal else { return }
        let text = result.bestTranscription.formattedString.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty else { fail("未识别到语音") }
        reply(["text": text])
    }
    request.append(buffer)
    request.endAudio()
    withExtendedLifetime((recognizer, task)) { dispatchMain() }
}

watchdog.setEventHandler { fail("操作超时") }
watchdog.schedule(deadline: .now() + 5)
watchdog.activate()

// TCC must identify the app, not the terminal or the Bridge that launched
// the command. Never request speech access when invoked as a child CLI.
guard getppid() == 1, Bundle.main.bundleURL.pathExtension == "app",
      Bundle.main.bundleIdentifier == "local.vibering.speech",
      let purpose = Bundle.main.object(forInfoDictionaryKey: "NSSpeechRecognitionUsageDescription") as? String,
      !purpose.isEmpty else {
    fail("请用 VibeRing Speech 应用启动器运行")
}

switch Array(CommandLine.arguments.dropFirst()) {
case []:
    transcribe()
case ["--check"]:
    check(SFSpeechRecognizer.authorizationStatus())
case ["--authorize"]:
    let status = SFSpeechRecognizer.authorizationStatus()
    if status == .notDetermined {
        watchdog.schedule(deadline: .now() + 90)
        SFSpeechRecognizer.requestAuthorization { newStatus in
            DispatchQueue.main.async { check(newStatus) }
        }
        dispatchMain()
    }
    check(status)
default:
    fail("参数无效")
}

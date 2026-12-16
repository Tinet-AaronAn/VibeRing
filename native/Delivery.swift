import Foundation
import CryptoKit

// Launch arguments cannot select a conversation or supply a prompt. Only a
// live, watch-confirmed draft in this user's Bridge can answer these steps.
struct Delivery {
    let nonce: String
    private let started = ProcessInfo.processInfo.systemUptime

    init?(_ line: String?) {
        guard let line, line.utf8.count == 64, line.allSatisfy(\.isHexDigit) else { return nil }
        nonce = line
    }

    private func request(_ step: String) -> [String: String]? {
        guard ProcessInfo.processInfo.systemUptime - started < 9 else { return nil }
        var address = sockaddr_un()
        let path = NSHomeDirectory() + "/.vibering/events.sock"
        guard path.utf8.count < MemoryLayout.size(ofValue: address.sun_path) else { return nil }
        address.sun_family = sa_family_t(AF_UNIX)
        address.sun_len = UInt8(MemoryLayout<sockaddr_un>.size)
        withUnsafeMutableBytes(of: &address.sun_path) { $0.copyBytes(from: path.utf8) }
        let fd = socket(AF_UNIX, SOCK_STREAM, 0)
        guard fd >= 0 else { return nil }
        defer { close(fd) }
        var timeout = timeval(tv_sec: 1, tv_usec: 0)
        var on: Int32 = 1
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, socklen_t(MemoryLayout.size(ofValue: on)))
        let size = socklen_t(MemoryLayout<timeval>.size)
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, size)
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, size)
        let connected = withUnsafePointer(to: &address) { pointer in
            pointer.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                connect(fd, $0, socklen_t(MemoryLayout<sockaddr_un>.size))
            }
        }
        var uid: uid_t = 0, gid: gid_t = 0
        guard connected == 0, getpeereid(fd, &uid, &gid) == 0, uid == getuid(),
              var data = try? JSONEncoder().encode(["type": "voice-step", "nonce": nonce, "step": step])
        else { return nil }
        data.append(10)
        let file = FileHandle(fileDescriptor: fd, closeOnDealloc: false)
        do {
            try file.write(contentsOf: data)
            var response = Data()
            while response.count < 1024, let chunk = try file.read(upToCount: 1024), !chunk.isEmpty {
                response.append(chunk)
                if response.last == 10 {
                    return try JSONDecoder().decode([String: String].self, from: response)
                }
            }
        } catch { return nil }
        return nil
    }

    func target() -> SurveyIndex? {
        guard let cid = request("target")?["target"], let id = UUID(uuidString: cid),
              id.uuidString.lowercased() == cid.lowercased() else { return nil }
        let salt = String(nonce.prefix(32))
        let digest = SHA256.hash(data: Data((salt + cid.lowercased()).utf8))
            .map { String(format: "%02x", $0) }.joined()
        return SurveyIndex(salt: salt, entries: [.init(kind: .conversation, slot: 1, digest: digest)])
    }

    func reviewedText() -> String? {
        guard let text = request("fill")?["text"], !text.isEmpty, text.count <= 48,
              text.utf8.count <= 160, !text.contains(where: \.isNewline),
              !text.unicodeScalars.contains(where: CharacterSet.controlCharacters.contains)
        else { return nil }
        return text
    }

    func permitPress() -> Bool { request("press")?["permit"] == "press" }
}

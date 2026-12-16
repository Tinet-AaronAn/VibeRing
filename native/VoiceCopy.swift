import AppKit

// A confirmed draft is plain text, never an instruction to paste or press Return.
// Keep it off Universal Clipboard and out of process arguments and logs.
func copyDraft(_ data: Data, to board: NSPasteboard) -> Bool {
    guard data.count <= 160, let text = String(data: data, encoding: .utf8),
          (1...48).contains(text.unicodeScalars.count),
          !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
          text.rangeOfCharacter(from: .controlCharacters.union(.newlines)) == nil else {
        return false
    }
    board.prepareForNewContents(with: .currentHostOnly)
    return board.setString(text, forType: .string)
}

switch Array(CommandLine.arguments.dropFirst()) {
case ["--self-test"]:
    let board = NSPasteboard.withUniqueName()
    defer { board.releaseGlobally() }
    let sample = "请继续检查"
    precondition(copyDraft(Data(sample.utf8), to: board))
    for invalid in ["", "  ", "换\n行", String(repeating: "长", count: 49)] {
        precondition(!copyDraft(Data(invalid.utf8), to: board))
    }
    precondition(board.string(forType: .string) == sample)
case ["--copy"]:
    guard copyDraft(FileHandle.standardInput.readDataToEndOfFile(), to: .general) else { exit(1) }
default:
    exit(2)
}

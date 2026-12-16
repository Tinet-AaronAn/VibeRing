import Foundation

// Pure Swift double: this executable is not linked to the AX adapter.
private final class Fake: Element {
    static func == (a: Fake, b: Fake) -> Bool { a === b }
    var role: String?
    var identifier: String?
    var children: [Fake]?
    var value: String?
    var title: String?
    var enabledAndPressable = true

    init(_ role: String, _ prefix: String, _ children: [Fake] = []) {
        self.role = role
        identifier = prefix + UUID().uuidString
        self.children = children
    }
}

private final class Fixture {
    let first = Fake("AXButton", "cursor.option:")
    let second = Fake("AXButton", "cursor.option:")
    let text = Fake("AXStaticText", "")
    let card: Fake
    let group: Fake
    let window: Fake
    var pid: Int32 = 42

    init(ask: Bool = false) {
        text.identifier = "cursor.full-context"
        text.value = ask ? "请选择测试颜色" : "测试动作：打印 café"
        first.title = ask ? "红色" : "Run"
        second.title = ask ? "蓝色" : "Skip"
        card = Fake("AXGroup", ask ? "cursor.ask:" : "cursor.run:", [text, first, second])
        group = Fake("AXGroup", "cursor.conversation:", [card])
        window = Fake("AXWindow", "", [group])
    }

    func read() -> Decision<Fake>? { Decision(window: window, pid: pid) }
}

@main
private struct Tests {
    static func main() {
        var readOnly = Session<Fake>(enabled: false)
        assert(readOnly.refresh { fatalError() }!.cards.isEmpty)
        let invalid = Choice(type: "choose", id: "stale", index: 0)
        let blocked = readOnly.choose(invalid, read: { fatalError() }, press: { _ in fatalError() },
                                      revoke: { _ in fatalError() })
        assert(blocked.message == "只读模式")

        let failures: [(Fixture) -> Void] = [
            { $0.group.identifier = nil },
            { $0.group.identifier = "cursor.conversation:focus" },
            { $0.window.children?.append(Fixture().group) },
            { $0.group.children?.append(Fixture().card) },
            { $0.group.role = "AXWebArea" },
            { $0.card.identifier = nil },
            { $0.second.identifier = $0.first.identifier },
            { $0.second.enabledAndPressable = false },
            { $0.second.title = "Run" },
            { $0.second.title = "Other" },
            { $0.text.value = "测试…" },
            { $0.text.value = "" },
            { $0.text.value = "测试\u{202e}A" },
            { $0.text.identifier = nil },
        ]
        for mutation in failures {
            let fixture = Fixture()
            mutation(fixture)
            assert(fixture.read() == nil)
        }

        let changes: [(Fixture) -> Void] = failures + [
            { $0.pid += 1 },
            { $0.text.value = "测试动作：打印 cafe\u{301}" },
            { $0.group.identifier = Fixture().group.identifier },
            { $0.card.identifier = Fixture().card.identifier },
            { $0.first.identifier = Fixture().first.identifier },
            { $0.card.children?[1] = Fixture().first },
        ]
        for mutation in changes {
            let fixture = Fixture()
            var session = Session<Fake>(enabled: true)
            let id = session.refresh(fixture.read)!.cards[0].id
            mutation(fixture)
            var revoked = false
            let result = session.choose(Choice(type: "choose", id: id, index: 0), read: fixture.read,
                                        press: { _ in fatalError() }, revoke: { revoked = $0.cards.isEmpty })
            assert(revoked && result.message.contains("撤销"))
        }

        for ask in [false, true] {
            let f = Fixture(ask: ask)
            var session = Session<Fake>(enabled: true)
            let old = session.refresh(f.read)!.cards[0]
            assert(old.options == (ask ? ["红色", "蓝色"] : ["Run", "Skip"]))
            assert(old.approval == !ask)
            assert(session.refresh(f.read) == nil)
            assert(session.refresh { nil }!.cards.isEmpty)
            let id = session.refresh(f.read)!.cards[0].id
            assert(old.id != id)
            let valid = Choice(type: "choose", id: id, index: 1)
            let stale = Choice(type: "choose", id: old.id, index: 0)
            let bad = Choice(type: "choose", id: id, index: 2)
            for invalid in [bad, stale] {
                _ = session.choose(invalid, read: { fatalError() }, press: { _ in fatalError() },
                                   revoke: { _ in fatalError() })
            }
            var pressed = [Fake]()
            var revoked = false
            for _ in 0..<2 {
                _ = session.choose(valid, read: f.read, press: {
                    assert(revoked)
                    pressed.append($0)
                    return ask // Exercise non-retry on failure too.
                }, revoke: { revoked = $0.cards.isEmpty })
            }
            assert(pressed == [f.second] && session.refresh(f.read) == nil)
        }
        let f = Fixture(ask: true)
        let original = f.read()!
        f.card.children?.swapAt(1, 2)
        assert(f.read()! != original)
        f.card.children?.swapAt(1, 2)
        f.second.title = "绿色"
        assert(f.read()! != original)
        print("模拟卡片校验通过")
    }
}

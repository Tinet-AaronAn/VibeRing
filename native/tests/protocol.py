"""Real CLI smoke tests; never enable actions."""
import json
import subprocess


def run(*args, lines=()):
    result = subprocess.run(
        [".build/vibering-ax", *args],
        input="".join(line + "\n" for line in lines),
        capture_output=True, text=True, timeout=10, check=True,
    )
    assert not result.stderr
    return [json.loads(line) for line in result.stdout.splitlines()]


probe, = run("probe")
assert isinstance(probe["ax_trusted"], bool)
assert isinstance(probe["apps"], list)
if not probe["ax_trusted"]:
    assert not probe["candidate_found"]
    index = json.dumps({"salt": "0" * 32, "entries": []})
    report, = run("survey-map", lines=[index])
    assert not report["ax_trusted"] and "mapping" not in report and not report["visited"]
    assert run("survey-ask", lines=[index]) == [{"result": "not_trusted"}]
    for args in [("survey",), ("survey", "--enable-electron"),
                 ("survey", "--enable-electron", "--wait-for-editor")]:
        survey, = run(*args)
        assert not survey["ax_trusted"] and "electron" not in survey
        assert survey["candidates"] == []
        assert all(survey[k] == 0 for k in ("buttons", "radioButtons", "webAreas", "visited", "windows"))

sample = json.dumps({"type": "choose", "id": "demo", "index": 0})
snapshot, bad, oversized, ack = run("watch", lines=["{", " " * 4097 + sample, sample])
assert snapshot == {"type": "cards", "cards": []}
assert bad["type"] == oversized["type"] == "ack"
assert bad["id"] == oversized["id"] == ""
assert ack == {"type": "ack", "id": "demo", "message": "只读模式"}
print("只读 CLI 协议通过")

# Non-interactive invocation cannot request permission. Odd byte counts
# exercise both FIFOs and Launch Services without invoking recognition.
for args, size, expected in [
    (["--authorize"], 0, "请在交互式终端中授权"),
    ([], 1, "音频采样不完整"),
    ([], 479999, "音频采样不完整"),
    ([], 480001, "音频超过15秒"),
]:
    result = subprocess.run([".build/vibering-speech", *args], input=bytes(size),
                            capture_output=True, timeout=10)
    assert result.returncode == 1 and json.loads(result.stdout) == {"error": expected}, result.stdout
print("独立语音应用启动和音频管道测试通过")

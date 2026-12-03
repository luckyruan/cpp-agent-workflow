import json
from pathlib import Path
import subprocess
import sys

exe = Path(sys.argv[1]).resolve()
root = Path(__file__).resolve().parents[1]


def invoke(data, expected, *options):
    run = subprocess.run([str(exe), *options], input=data, capture_output=True, timeout=5)
    result = json.loads(run.stdout)
    if run.returncode != expected:
        raise AssertionError((run.returncode, expected, result))
    return result


demo = invoke((root / "examples/workflow.json").read_bytes(), 0, "--workers", "2")
values = {task["id"]: task["value"] for task in demo["tasks"]}
assert values == {"report": "Workflow complete", "title": "Workflow", "initial": 20, "total": 42}
partial = invoke(b'{"tasks":[{"id":"a","tool":"sum","args":{"items":[{"from":"missing"}]}}]}', 1)
assert partial["tasks"][0]["status"] == "failed"
assert "declared dependency" in partial["tasks"][0]["error"]
assert "workers" in invoke(b"{}", 2, "--workers", "0")["error"]
assert "1 MiB" in invoke(b" " * (1024 * 1024 + 1), 2)["error"]
assert "nesting" in invoke(b'[' * 70 + b'0' + b']' * 70, 2)["error"]
print("5 CLI cases passed")

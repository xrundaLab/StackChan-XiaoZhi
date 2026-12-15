#!/usr/bin/env python3
# 通过腾讯云 TAT（自动化助手）在实例上执行 shell 命令，无需 SSH。
# 用法：
#   echo '<shell 命令>' | ~/esp/poc_venv/bin/python scripts/tat_run.py
#   ~/esp/poc_venv/bin/python scripts/tat_run.py '<shell 命令>'
import base64
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import asr_stream_server as a  # noqa: E402

from tencentcloud.common import credential  # noqa: E402
from tencentcloud.tat.v20201028 import models, tat_client  # noqa: E402

INSTANCE = "ins-7typbyn8"
REGION = "ap-tokyo"


def run(cmd, timeout=180):
    a.load_dotenv()
    cred = credential.Credential(os.environ["TENCENT_SECRET_ID"], os.environ["TENCENT_SECRET_KEY"])
    client = tat_client.TatClient(cred, REGION)
    req = models.RunCommandRequest()
    req.InstanceIds = [INSTANCE]
    req.Content = base64.b64encode(cmd.encode()).decode()
    req.CommandType = "SHELL"
    req.Timeout = timeout
    inv = client.RunCommand(req).InvocationId
    for _ in range(timeout // 2 + 10):
        time.sleep(2)
        dreq = models.DescribeInvocationTasksRequest()
        f = models.Filter()
        f.Name = "invocation-id"
        f.Values = [inv]
        dreq.Filters = [f]
        tasks = client.DescribeInvocationTasks(dreq).InvocationTaskSet
        if not tasks:
            continue
        t = tasks[0]
        if t.TaskStatus in ("SUCCESS", "FAILED", "TIMEOUT", "TERMINATED"):
            out = ""
            if t.TaskResult and t.TaskResult.Output:
                out = base64.b64decode(t.TaskResult.Output).decode("utf-8", "replace")
            return t.TaskStatus, out
    return "UNKNOWN", ""


if __name__ == "__main__":
    command = sys.stdin.read() if len(sys.argv) < 2 else " ".join(sys.argv[1:])
    status, output = run(command)
    print(f"[status] {status}")
    print(output)
    sys.exit(0 if status == "SUCCESS" else 1)

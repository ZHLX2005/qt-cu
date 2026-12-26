"""本地 mock「视觉模型」：OpenAI 兼容 /chat/completions SSE，专门驱动 computer-use loop。

用途：在没有可用的「视觉」大模型时，端到端验证 VoiceChat 的 vision 请求协议 + SSE 流式动作解析 + loop。

行为：
  - 第 1 次请求（messages 里还没有 assistant 回复）：回放
        circle CX CY 46 color=red width=5 ttl=60000
        click CX CY
  - 第 2 次请求（上一条 assistant 回复里含 click）：回放
        label CX CY-75 "已点击" color=green
        say "我点击了目标按钮。"
        done "本地 mock 视觉模型：点击并标注完成"
  - 目标坐标由 URL query 参数 nx/ny 传入（真实视觉模型是自己从截图里算坐标）。
  - 第一条命令行故意从中间切成两个 SSE chunk，用来验证客户端「半行缓冲」不会提前执行。
  - 每个请求的摘要（是否带 image_url、JPEG base64 长度、消息角色序列…）追加写入 --log 指定的 jsonl。

用法：
    python tools/chatprobe/mock_cu_server.py --port 18081 --log evindence/e2e/mock_cu_requests.jsonl
"""
import argparse
import json
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse


def build_reply(messages, nx, ny):
    assistants = [m for m in messages if m.get("role") == "assistant"]
    last = ""
    if assistants:
        c = assistants[-1].get("content")
        last = c if isinstance(c, str) else json.dumps(c, ensure_ascii=False)
    if "done" in last:
        return 'done "重复请求，直接结束"\n'
    if "click" in last:
        return (
            f'label {nx} {max(0, ny - 75)} "已点击" color=green\n'
            'say "我点击了目标按钮。"\n'
            'done "本地 mock 视觉模型：点击并标注完成"\n'
        )
    return f"circle {nx} {ny} 60 color=red width=5 ttl=60000\nclick {nx} {ny}\n"


class Handler(BaseHTTPRequestHandler):
    server_version = "MockVisionCU/1.0"

    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(length)
        try:
            payload = json.loads(raw.decode("utf-8"))
        except Exception:
            payload = {}
        model = payload.get("model", "unknown")
        messages = payload.get("messages") or []
        qs = parse_qs(urlparse(self.path).query)
        nx = int(qs.get("nx", ["500"])[0])
        ny = int(qs.get("ny", ["500"])[0])

        roles = [m.get("role") for m in messages]
        image_parts = 0
        jpeg_data_url = 0
        image_b64_chars = 0
        text_parts = 0
        sys_prompt_chars = 0
        system_has_dsl_doc = False
        for m in messages:
            c = m.get("content")
            if isinstance(c, list):
                for part in c:
                    t = part.get("type")
                    if t == "image_url":
                        image_parts += 1
                        url = (part.get("image_url") or {}).get("url", "")
                        prefix = "data:image/jpeg;base64,"
                        if url.startswith(prefix):
                            jpeg_data_url += 1
                            image_b64_chars += len(url) - len(prefix)
                    elif t == "text":
                        text_parts += 1
            elif isinstance(c, str) and m.get("role") == "system":
                sys_prompt_chars = len(c)
                system_has_dsl_doc = ("circle" in c) and ("done" in c)

        last_msg = messages[-1] if messages else {}
        last_content = last_msg.get("content")
        last_has_image = isinstance(last_content, list) and any(
            p.get("type") == "image_url" for p in last_content or []
        )

        reply = build_reply(messages, nx, ny)
        entry = {
            "ts": time.time(),
            "model": model,
            "roles": roles,
            "messages": len(messages),
            "image_parts": image_parts,
            "jpeg_data_url_parts": jpeg_data_url,
            "image_b64_chars": image_b64_chars,
            "text_parts": text_parts,
            "system_prompt_chars": sys_prompt_chars,
            "system_has_dsl_doc": system_has_dsl_doc,
            "last_message_has_image": last_has_image,
            "reply": reply,
        }
        if getattr(self.server, "log_path", ""):
            with open(self.server.log_path, "a", encoding="utf-8") as f:
                f.write(json.dumps(entry, ensure_ascii=False) + "\n")
        self.server.request_count += 1

        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Cache-Control", "no-cache")
        self.end_headers()

        # 把第一条命令行从中间切开成两个 chunk，验证客户端半行缓冲
        chunks = []
        for i, ln in enumerate(reply.splitlines(keepends=True)):
            if i == 0 and len(ln) > 14 and " " in ln:
                cut = ln.index(" ") + 5
                chunks.append(ln[:cut])
                chunks.append(ln[cut:])
            else:
                chunks.append(ln)

        for ch in chunks:
            obj = {
                "id": "chatcmpl-mock-cu",
                "object": "chat.completion.chunk",
                "model": model,
                "choices": [{"index": 0, "delta": {"content": ch}}],
            }
            self.wfile.write(("data: " + json.dumps(obj, ensure_ascii=False) + "\n\n").encode("utf-8"))
            self.wfile.flush()
            time.sleep(0.06)
        tail = {
            "id": "chatcmpl-mock-cu",
            "object": "chat.completion.chunk",
            "model": model,
            "choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}],
        }
        self.wfile.write(("data: " + json.dumps(tail) + "\n\n").encode("utf-8"))
        self.wfile.write(b"data: [DONE]\n\n")
        self.wfile.flush()

    def log_message(self, *args):
        pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=18081)
    ap.add_argument("--log", default="")
    args = ap.parse_args()
    srv = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    srv.log_path = args.log
    srv.request_count = 0
    print(f"[mock-cu] listening on http://127.0.0.1:{args.port} (log={args.log or 'off'})", flush=True)
    srv.serve_forever()


if __name__ == "__main__":
    main()
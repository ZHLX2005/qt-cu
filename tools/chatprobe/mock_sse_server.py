"""本地 OpenAI 兼容 /chat/completions SSE 模拟服务，用于验证 Qt 客户端流式解析。"""
import json
import time
from http.server import BaseHTTPRequestHandler, HTTPServer


class Handler(BaseHTTPRequestHandler):
    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(length)
        try:
            payload = json.loads(raw.decode("utf-8"))
        except Exception:
            payload = {}
        auth = self.headers.get("Authorization", "")
        prompt = ""
        for m in payload.get("messages", []):
            if m.get("role") == "user":
                prompt = m.get("content", "")
        model = payload.get("model", "unknown")

        if not auth.startswith("Bearer ") or len(auth) < 12:
            self.send_response(401)
            self.send_header("Content-Type", "application/json")
            self.end_headers()
            self.wfile.write(b'{"error":{"message":"missing api key"}}')
            return

        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Cache-Control", "no-cache")
        self.end_headers()

        reply = f"收到你说的「{prompt}」，我是本地模拟的 {model} 流式回答。"
        step = 4
        for i in range(0, len(reply), step):
            chunk = {
                "id": "chatcmpl-mock",
                "object": "chat.completion.chunk",
                "model": model,
                "choices": [{"index": 0, "delta": {"content": reply[i:i + step]}}],
            }
            self.wfile.write(("data: " + json.dumps(chunk, ensure_ascii=False) + "\n\n").encode("utf-8"))
            self.wfile.flush()
            time.sleep(0.05)
        self.wfile.write(b"data: [DONE]\n\n")
        self.wfile.flush()

    def log_message(self, *args):
        pass


if __name__ == "__main__":
    HTTPServer(("127.0.0.1", 18080), Handler).serve_forever()

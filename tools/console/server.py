"""Local static HTTP server for the Smart Fish Tank Web Serial Console."""

import argparse
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import socket
import webbrowser


HOST = "127.0.0.1"
PORT = 18080


class ConsoleServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True


class NoCacheHandler(SimpleHTTPRequestHandler):
    """Serve local console assets with no-cache headers so updates apply at once."""

    def end_headers(self) -> None:
        self.send_header("Cache-Control", "no-store, no-cache, must-revalidate")
        self.send_header("Pragma", "no-cache")
        super().end_headers()

    def log_message(self, format: str, *args: object) -> None:
        pass


def is_port_in_use(host: str, port: int) -> bool:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.settimeout(0.3)
        return sock.connect_ex((host, port)) == 0


def main() -> None:
    parser = argparse.ArgumentParser(description="Smart Fish Tank Console Server")
    parser.add_argument("--port", type=int, default=PORT)
    parser.add_argument("--no-browser", action="store_true")
    args = parser.parse_args()

    url = f"http://{HOST}:{args.port}/"
    root = Path(__file__).resolve().parent

    if is_port_in_use(HOST, args.port):
        print(f"[Console] Already running at {url}")
        if not args.no_browser:
            webbrowser.open(url)
        return

    handler = partial(NoCacheHandler, directory=str(root))
    server = ConsoleServer((HOST, args.port), handler)
    print(f"[Console] Serving {root} -> {url}")
    print("[Console] Press Ctrl+C (or close window) to stop.")

    if not args.no_browser:
        webbrowser.open(url)

    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n[Console] Stopped.")
    finally:
        server.server_close()


if __name__ == "__main__":
    main()

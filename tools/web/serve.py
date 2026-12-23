#!/usr/bin/env python3
import argparse
import functools
import http.server
import socketserver


class Handler(http.server.SimpleHTTPRequestHandler):
    extensions_map = {
        **http.server.SimpleHTTPRequestHandler.extensions_map,
        ".js": "text/javascript",
        ".wasm": "application/wasm",
        ".data": "application/octet-stream",
        ".pak": "application/octet-stream",
    }


def main():
    parser = argparse.ArgumentParser(description="Serve a Fury3D web export without isolation headers")
    parser.add_argument("directory", help="Static deployment directory")
    parser.add_argument("--port", type=int, default=8080)
    args = parser.parse_args()
    handler = functools.partial(Handler, directory=args.directory)
    with socketserver.TCPServer(("127.0.0.1", args.port), handler) as server:
        print(f"Serving {args.directory} at http://127.0.0.1:{server.server_address[1]}/", flush=True)
        server.serve_forever()


if __name__ == "__main__":
    main()

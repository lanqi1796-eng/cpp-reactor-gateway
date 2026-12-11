#!/usr/bin/env python3
"""Local demonstration backend: GET/POST/HEAD, query, chunked, EOF and faults."""
import argparse
from gateway_integration import Backend, Handler

if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--port', type=int, default=9999)
    args = parser.parse_args()
    with Backend(('127.0.0.1', args.port), Handler) as server:
        print(f'Demo HTTP backend listening on 127.0.0.1:{args.port}', flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass

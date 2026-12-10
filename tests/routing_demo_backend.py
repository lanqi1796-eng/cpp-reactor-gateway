#!/usr/bin/env python3
"""Start the six mock backends referenced by config/gateway.json."""
import argparse
import threading
from http.server import ThreadingHTTPServer
from routing_integration import Handler

if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--base-port', type=int, default=9001)
    args = parser.parse_args()
    if not 1 <= args.base_port <= 65530:
        parser.error('invalid base port')
    servers = []
    threads = []
    try:
        for i, name in enumerate(('User-A','User-B','Admin','Order-A','Order-B','Order-C')):
            server = ThreadingHTTPServer(('127.0.0.1', args.base_port+i), Handler)
            server.identity = name
            servers.append(server)
            t = threading.Thread(target=server.serve_forever, daemon=True)
            t.start(); threads.append(t)
            print(f'{name}: http://127.0.0.1:{server.server_port}', flush=True)
        threading.Event().wait()
    except KeyboardInterrupt:
        pass
    finally:
        for server in servers:
            server.shutdown();server.server_close()
        for t in threads:
            t.join()

#!/usr/bin/env python3
"""Local low-overhead fixed-response HTTP backend; not a production server."""
import argparse
import asyncio

async def handle(reader, writer):
    try:
        await asyncio.wait_for(reader.readuntil(b'\r\n\r\n'), 5)
        writer.write(RESPONSE)
        await writer.drain()
    except (OSError, asyncio.TimeoutError, asyncio.IncompleteReadError, asyncio.LimitOverrunError):
        pass
    finally:
        writer.close()
        try:
            await writer.wait_closed()
        except OSError:
            pass

async def main():
    global RESPONSE
    p = argparse.ArgumentParser()
    p.add_argument('--port', type=int, default=0)
    p.add_argument('--body-bytes', type=int, default=1024)
    args = p.parse_args()
    body = b'x' * args.body_bytes
    RESPONSE = b'HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nConnection: close\r\nContent-Length: ' + str(len(body)).encode() + b'\r\n\r\n' + body
    server = await asyncio.start_server(handle, '127.0.0.1', args.port, backlog=4096)
    print(server.sockets[0].getsockname()[1], flush=True)
    async with server:
        await server.serve_forever()

if __name__ == '__main__':
    asyncio.run(main())

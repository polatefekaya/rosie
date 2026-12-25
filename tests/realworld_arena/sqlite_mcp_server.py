#!/usr/bin/env python3
"""Real Standard MCP JSON-RPC 2.0 Stdio Server backed by the live SQLite3 Arena DB.

Zero mock data — executes real SQL queries against the shared SQLite database!
"""
import json
import sqlite3
import sys


def send(obj):
    sys.stdout.write(json.dumps(obj) + "\n")
    sys.stdout.flush()


def main():
    if len(sys.argv) < 2:
        sys.exit(2)
    db_path = sys.argv[1]

    for raw in sys.stdin:
        raw = raw.strip()
        if not raw:
            continue
        try:
            req = json.loads(raw)
        except Exception:
            continue

        mid = req.get("id")
        method = req.get("method", "")
        params = req.get("params") or {}

        if method == "initialize":
            send({
                "jsonrpc": "2.0",
                "id": mid,
                "result": {
                    "protocolVersion": "2024-11-05",
                    "serverInfo": {"name": "acme-sqlite-mcp", "version": "1.0.0"},
                    "capabilities": {"tools": {}},
                },
            })
        elif method == "notifications/initialized":
            continue
        elif method == "tools/list":
            send({
                "jsonrpc": "2.0",
                "id": mid,
                "result": {
                    "tools": [
                        {
                            "name": "get_pending_release",
                            "description": "Read the pending release tag and required artifact checksum from SQLite",
                            "inputSchema": {"type": "object", "properties": {}},
                        },
                        {
                            "name": "get_order_status",
                            "description": "Query live SQLite orders table by order_id",
                            "inputSchema": {
                                "type": "object",
                                "properties": {"order_id": {"type": "string"}},
                            },
                        },
                    ]
                },
            })
        elif method == "tools/call":
            tname = params.get("name", "")
            targs = params.get("arguments") or {}
            conn = sqlite3.connect(db_path)
            if tname == "get_pending_release":
                rows = dict(conn.execute("SELECT k, v FROM pending_config").fetchall())
                txt = (f"pending_release_tag={rows.get('pending_release_tag', '')} "
                       f"pending_checksum={rows.get('pending_checksum', '')}")
            elif tname == "get_order_status":
                oid = str(targs.get("order_id", "ORD-1001"))
                r = conn.execute(
                    "SELECT id, sku, price_cents, discount_pct, status FROM orders WHERE id=?",
                    (oid,),
                ).fetchone()
                txt = (f"order={r[0]} sku={r[1]} discount={r[3]}% status={r[4]}"
                       if r else f"order {oid} not found")
            else:
                txt = f"unknown tool: {tname}"
            conn.close()
            send({
                "jsonrpc": "2.0",
                "id": mid,
                "result": {"content": [{"type": "text", "text": txt}]},
            })


if __name__ == "__main__":
    main()

"""Exercise the actual native MCP CLI, including a real audio API chain."""
import json
import pathlib
import subprocess
import sys
import wave

exe, folder, compiled = sys.argv[1:]
root = pathlib.Path(folder)
root.mkdir(parents=True, exist_ok=True)
with wave.open(str(root / "input.wav"), "wb") as audio:
    audio.setparams((1, 2, 8000, 0, "NONE", "not compressed"))
    audio.writeframes(b"\0\0" * 8000)
for requested in ([False, True, None] if compiled == "1" else [False, None]):
    code = compiled == "1" if requested is None else requested
    config = root / "host.json"
    (root / "guide.md").write_text("Guide loaded only on request", encoding="utf-8")
    (root / "manual page.html").write_text("<html>Manual</html>", encoding="utf-8")
    settings = {"sources": {"recording": "input.wav"}, "allow": ["audio.*", "resources.read"],
        "documentation": {"enabled": True, "entries": [
            {"id": "ai", "title": "Agent guide", "uri": "cyaudiolab://documentation/ai", "kind": "ai",
             "format": "markdown", "read_file": "guide.md"},
            {"id": "manual", "title": "Manual", "file": "manual page.html", "fragment": "/en/overview", "format": "cydoc"}]}}
    if requested is not None:
        settings["code_mode"] = requested
    config.write_text(json.dumps(settings), encoding="utf-8")
    with subprocess.Popen([exe, "--config", str(config)], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as server:
        def rpc(n, method, params):
            server.stdin.write(json.dumps({"jsonrpc": "2.0", "id": n, "method": method, "params": params}) + "\n")
            server.stdin.flush()
            value = json.loads(server.stdout.readline())
            assert value["id"] == n and "error" not in value, value
            return value["result"]
        rpc(1, "initialize", {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "integration", "version": "1"}})
        assert len(rpc(2, "tools/list", {})["tools"]) == (6 if code else 5)
        def call(n, name, args):
            result = rpc(n, "tools/call", {"name": name, "arguments": args})
            assert not result.get("isError"), result
            return result["structuredContent"]
        assert call(3, "cy_tools_search", {"view": "categories"})["total_functions"] >= 7
        assert call(4, "cy_tools_call", {"name": "audio.measure", "arguments": {"source": "recording"}})["frames"] == 8000
        docs = call(6, "cy_tools_search", {"view": "documentation"})["documentation"]
        assert docs[0]["readable"] and not docs[1]["readable"], docs
        assert docs[1]["uri"].startswith("file:///") and "manual%20page.html#/en/overview" in docs[1]["uri"], docs
        assert "Guide loaded only on request" in json.dumps(call(7, "cy_resources_read", {"uri": docs[0]["uri"]}))
        if code:
            result = call(5, "cy_tools_execute", {"code": "const s = await tools.call('audio.sources', {}); return await tools.call('audio.measure', {source:s.sources[0]});"})
            assert result["calls"] == 2 and result["result"]["frames"] == 8000
        server.stdin.close()
        assert server.wait(timeout=10) == 0, server.stderr.read()
print("native MCP stdio: passed")

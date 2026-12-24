import json
import threading
import time
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from solis import Pipeline, State

DEFAULT_PIPELINE = (
    "timersrc name=src_fast interval_ms=500 message=FastSensor ! "
    "tee name=t ! queue ! consolesink name=sink_a "
    "t. ! identity name=proc_b ! consolesink name=sink_b"
)

HTML_PAGE = r"""<!DOCTYPE html>
<html lang="vi">
<head>
  <meta charset="utf-8" />
  <title>SOLIS Control Plane Dashboard</title>
  <style>
    body { font-family: system-ui, sans-serif; margin: 20px; background: #0f172a; color: #e2e8f0; }
    h1 { font-size: 20px; margin-bottom: 12px; color: #38bdf8; }
    .card { background: #1e293b; border-radius: 8px; padding: 16px; margin-bottom: 16px; }
    textarea, input, select { background: #0f172a; color: #f8fafc; border: 1px solid #334155; border-radius: 6px; padding: 8px; font-family: monospace; }
    textarea { width: 100%; height: 72px; box-sizing: border-box; }
    button { background: #0284c7; color: white; border: none; border-radius: 6px; padding: 8px 14px; cursor: pointer; font-weight: 600; margin-right: 6px; }
    button:hover { background: #0369a1; }
    button.play { background: #16a34a; }
    button.stop { background: #dc2626; }
    #mermaid-box { background: #ffffff; color: #0f172a; border-radius: 6px; padding: 16px; overflow-x: auto; min-height: 160px; }
    #logs { height: 180px; overflow-y: auto; background: #020617; padding: 10px; border-radius: 6px; font-family: monospace; font-size: 13px; }
    .row { display: flex; gap: 8px; flex-wrap: wrap; align-items: center; margin-top: 10px; }
    pre { margin: 0; white-space: pre-wrap; font-family: monospace; }
  </style>
</head>
<body>
  <h1>SOLIS Control Plane & Live Topology</h1>

  <div class="card">
    <textarea id="desc">__DEFAULT_DESC__</textarea>
    <div class="row">
      <button onclick="launch()">1. Parse & Render</button>
      <button class="play" onclick="setState(3)">PLAYING</button>
      <button class="play" style="background:#ca8a04" onclick="setState(2)">PAUSED</button>
      <button class="stop" onclick="setState(0)">STOP (NULL)</button>
      <select id="dir" onchange="refreshGraph()">
        <option value="LR">Left -> Right (LR)</option>
        <option value="TD">Top -> Down (TD)</option>
      </select>
    </div>
  </div>

  <div class="card">
    <div id="mermaid-box">Đang tải sơ đồ Pipeline...</div>
  </div>

  <div class="card">
    <strong>Hot-Reload Property (Live)</strong>
    <div class="row">
      <input id="el" placeholder="element name (vd: src_fast)" size="24" />
      <input id="key" placeholder="key (vd: interval_ms)" size="20" />
      <input id="val" placeholder="value (vd: 100)" size="24" />
      <button onclick="setProp()">Apply Property</button>
    </div>
  </div>

  <div class="card">
    <strong>Bus Telemetry & Events</strong>
    <div id="logs"></div>
  </div>

<script>
  async function api(path, body) {
    const res = await fetch(path, {
      method: body ? 'POST' : 'GET',
      headers: { 'Content-Type': 'application/json' },
      body: body ? JSON.stringify(body) : undefined
    });
    return res.json();
  }

  function escHtml(s) {
    return s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
  }

  function renderMermaid(code) {
    const box = document.getElementById('mermaid-box');
    const lines = code.split(/\r?\n/).map(l => l.trim()).filter(Boolean);
    const isTD = lines[0] && lines[0].includes('TD');
    const nodes = [], nodeMap = {}, edges = [];

    for (const line of lines.slice(1)) {
      const edgeMatch = line.match(/^(\w+)\s*-->(?:\|"([^"]*)"\|)?\s*(\w+)$/);
      if (edgeMatch) {
        edges.push({ from: edgeMatch[1], label: edgeMatch[2] || '', to: edgeMatch[3] });
        continue;
      }
      const nodeMatch = line.match(/^(\w+)(\(\["|\{\{"|\(")(.+?)("\]\)|"\}\}|"\))$/);
      if (nodeMatch) {
        const [, id, shape, rawLabel] = nodeMatch;
        const parts = rawLabel.split('<br/>').map(p => p.replace(/<\/?[^>]+>/g, ''));
        const node = { id, shape, lines: parts, layer: 0, order: 0 };
        nodes.push(node);
        nodeMap[id] = node;
      }
    }

    if (!nodes.length) {
      box.innerHTML = '<pre>' + escHtml(code) + '</pre>';
      return;
    }

    let changed = true;
    while (changed) {
      changed = false;
      for (const e of edges) {
        const u = nodeMap[e.from], v = nodeMap[e.to];
        if (u && v && v.layer <= u.layer && v.layer < nodes.length) {
          v.layer = u.layer + 1;
          changed = true;
        }
      }
    }

    const layers = {};
    nodes.forEach(n => {
      (layers[n.layer] = layers[n.layer] || []).push(n);
      n.order = layers[n.layer].length - 1;
      n.w = Math.max(150, Math.max(...n.lines.map(s => s.length)) * 7.8 + 28);
      n.h = Math.max(46, n.lines.length * 18 + 20);
    });

    const gapX = isTD ? 250 : 280, gapY = isTD ? 150 : 125;
    nodes.forEach(n => {
      n.x = 30 + (isTD ? n.order * gapX : n.layer * gapX);
      n.y = 30 + (isTD ? n.layer * gapY : n.order * gapY);
    });

    const maxW = Math.max(...nodes.map(n => n.x + n.w)) + 40;
    const maxH = Math.max(...nodes.map(n => n.y + n.h)) + 40;
    const svgNS = 'http://w3.org';
    let svg = `<svg width="${maxW}" height="${maxH}" viewBox="0 0 ${maxW} ${maxH}" xmlns="${svgNS}">
      <defs><marker id="arr" markerWidth="10" markerHeight="7" refX="9" refY="3.5" orient="auto">
        <polygon points="0 0, 10 3.5, 0 7" fill="#475569"/></marker></defs>`;

    for (const e of edges) {
      const u = nodeMap[e.from], v = nodeMap[e.to];
      if (!u || !v) continue;
      const x1 = isTD ? u.x + u.w / 2 : u.x + u.w, y1 = isTD ? u.y + u.h : u.y + u.h / 2;
      const x2 = isTD ? v.x + v.w / 2 : v.x,       y2 = isTD ? v.y : v.y + v.h / 2;
      const mx = (x1 + x2) / 2, my = (y1 + y2) / 2;
      svg += `<path d="M${x1},${y1} C${isTD ? x1 : mx},${isTD ? my : y1} ${isTD ? x2 : mx},${isTD ? my : y2} ${x2},${y2}"
        stroke="#64748b" stroke-width="2" fill="none" marker-end="url(#arr)"/>`;
      if (e.label) {
        svg += `<rect x="${mx - e.label.length * 4 - 6}" y="${my - 10}" width="${e.label.length * 8 + 12}" height="18" rx="4" fill="#f1f5f9" stroke="#cbd5e1"/>
          <text x="${mx}" y="${my + 3}" text-anchor="middle" font-size="11" font-family="monospace" fill="#0f172a">${escHtml(e.label)}</text>`;
      }
    }

    for (const n of nodes) {
      const rx = n.shape === '(["' ? 22 : (n.shape === '{{"' ? 4 : 8);
      const fill = n.shape === '(["' ? '#e0f2fe' : (n.shape === '{{"' ? '#fef3c7' : '#f8fafc');
      const stroke = n.shape === '(["' ? '#0284c7' : (n.shape === '{{"' ? '#d97706' : '#475569');
      svg += `<rect x="${n.x}" y="${n.y}" width="${n.w}" height="${n.h}" rx="${rx}" fill="${fill}" stroke="${stroke}" stroke-width="2"/>`;
      n.lines.forEach((txt, idx) => {
        const fw = idx === 0 ? 'bold' : 'normal';
        const fs = idx === 0 ? 13 : 11;
        svg += `<text x="${n.x + n.w / 2}" y="${n.y + 22 + idx * 17}" text-anchor="middle" font-size="${fs}" font-weight="${fw}" font-family="monospace" fill="#0f172a">${escHtml(txt)}</text>`;
      });
    }
    svg += '</svg>';
    box.innerHTML = svg;
  }

  async function launch() {
    try {
      const data = await api('/api/launch', {
        desc: document.getElementById('desc').value,
        dir: document.getElementById('dir').value
      });
      if (data.error) { alert(data.error); return; }
      renderMermaid(data.mermaid);
    } catch (err) {
      document.getElementById('mermaid-box').innerText = 'Error: ' + err;
    }
  }

  async function refreshGraph() {
    const data = await api('/api/mermaid?dir=' + document.getElementById('dir').value);
    if (data.mermaid) renderMermaid(data.mermaid);
  }

  async function setState(s) {
    const data = await api('/api/state', { state: s });
    if (data.error) alert(data.error);
  }

  async function setProp() {
    const data = await api('/api/prop', {
      element: document.getElementById('el').value,
      key: document.getElementById('key').value,
      value: document.getElementById('val').value
    });
    if (data.error) alert(data.error);
    else refreshGraph();
  }

  setInterval(async () => {
    try {
      const data = await api('/api/logs');
      if (data.logs) {
        const el = document.getElementById('logs');
        el.innerHTML = data.logs.map(l => `<div>${escHtml(l)}</div>`).join('');
      }
    } catch (e) {}
  }, 1000);

  launch();
</script>
</body>
</html>
"""

class ControlState:
    def __init__(self):
        self.lock = threading.Lock()
        self.pipe = Pipeline()
        self.logs = deque(maxlen=100)
        self._stop = False
        self._bus_thread = threading.Thread(target=self._poll_bus, daemon=True)
        self._bus_thread.start()

    def _poll_bus(self):
        while not self._stop:
            msg = None
            with self.lock:
                if self.pipe._handle:
                    msg = self.pipe.pop_message(timeout_ms=0)
            if msg:
                line = f"[{msg['type'].name}] [{msg['source_name']}] {msg['text']}"
                if msg["debug_info"]:
                    line += f" ({msg['debug_info']})"
                self.logs.append(line)
            else:
                time.sleep(0.05)

STATE = ControlState()

class Handler(BaseHTTPRequestHandler):
    def _send_json(self, obj, status=200):
        raw = json.dumps(obj).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def do_GET(self):
        if self.path == "/":
            html = HTML_PAGE.replace("__DEFAULT_DESC__", DEFAULT_PIPELINE).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(html)))
            self.end_headers()
            self.wfile.write(html)
        elif self.path.startswith("/api/mermaid"):
            direction = "TD" if "dir=TD" in self.path else "LR"
            with STATE.lock:
                diagram = STATE.pipe.to_mermaid(direction=direction)
            self._send_json({"mermaid": diagram})
        elif self.path == "/api/logs":
            self._send_json({"logs": list(STATE.logs)})
        else:
            self.send_error(404)

    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        body = json.loads(self.rfile.read(length) or b"{}")
        try:
            with STATE.lock:
                if self.path == "/api/launch":
                    STATE.logs.clear()
                    STATE.pipe.launch(body["desc"])
                    return self._send_json({"mermaid": STATE.pipe.to_mermaid(direction=body.get("dir", "LR"))})
                if self.path == "/api/state":
                    ok = STATE.pipe.set_state(State(int(body["state"])))
                    return self._send_json({"ok": ok} if ok else {"error": "Failed to change pipeline state"})
                if self.path == "/api/prop":
                    ok = STATE.pipe.set_property(body["element"], body["key"], body["value"])
                    if ok:
                        return self._send_json({"ok": True})
                    return self._send_json({"error": f"Element '{body['element']}' not found"})
        except Exception as exc:
            return self._send_json({"error": str(exc)}, status=400)

    def log_message(self, format, *args):
        pass


if __name__ == "__main__":
    server = ThreadingHTTPServer(("0.0.0.0", 8080), Handler)
    print("SOLIS Dashboard running at http://localhost:8080 (Press Ctrl+C to stop)")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        STATE._stop = True
        STATE.pipe.close()
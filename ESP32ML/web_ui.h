#pragma once
#include <pgmspace.h>

const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0">
  <title>ESP32 BT Transmitter</title>
  <link rel="stylesheet" href="/style.css">
</head>
<body>
  <div class="card">
    <h1>XB13 Remote</h1>
    <div id="status" class="status">Ready</div>
    <div id="tracks" class="grid"></div>
    <button class="btn stop" onclick="sendCmd(0, 'Stopped')">■ STOP</button>
  </div>

  <script>
    async function sendCmd(id, label) {
      const st = document.getElementById('status');
      st.textContent = 'Sending...';
      try {
        const res = await fetch('/' + id);
        if (res.ok) st.textContent = id === 0 ? 'Stopped' : 'Playing: ' + label;
      } catch (e) {
        st.textContent = 'Connection error';
      }
    }

    async function loadTracks() {
      const box = document.getElementById('tracks');
      try {
        const res = await fetch('/tracks');
        const lines = (await res.text()).trim().split('\n').filter(Boolean);
        box.innerHTML = '';
        lines.forEach(line => {
          const [id, ...nameParts] = line.split('|');
          const name = nameParts.join('|');
          const btn = document.createElement('button');
          btn.className = 'btn';
          btn.textContent = `${id}. ${name}`;
          btn.onclick = () => sendCmd(id, name);
          box.appendChild(btn);
        });
      } catch (e) {
        // Fallback buttons 1..5 if track list hasn't synced yet
        for (let i = 1; i <= 5; i++) {
          const btn = document.createElement('button');
          btn.className = 'btn';
          btn.textContent = 'Track ' + i;
          btn.onclick = () => sendCmd(i, 'Track ' + i);
          box.appendChild(btn);
        }
      }
    }
    loadTracks();
  </script>
</body>
</html>
)rawliteral";

const char STYLE_CSS[] PROGMEM = R"rawliteral(
* { box-sizing: border-box; margin: 0; padding: 0; font-family: system-ui, -apple-system, sans-serif; }
body {
  background: #0f1115; color: #e6e8ec;
  display: flex; justify-content: center; align-items: center;
  min-height: 100vh; padding: 16px;
}
.card {
  width: 100%; max-width: 420px; background: #181b22;
  border: 1px solid #2a2f3d; border-radius: 14px; padding: 20px;
}
h1 { font-size: 1.25rem; margin-bottom: 6px; text-align: center; }
.status {
  text-align: center; font-size: 0.9rem; color: #5eead4;
  background: #11141a; padding: 8px; border-radius: 8px; margin-bottom: 16px;
}
.grid { display: flex; flex-direction: column; gap: 10px; margin-bottom: 14px; }
.btn {
  width: 100%; padding: 14px 16px; border: 1px solid #303746;
  border-radius: 10px; background: #222733; color: #f3f4f6;
  font-size: 1rem; text-align: left; cursor: pointer;
  white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
}
.btn:active { background: #3b82f6; border-color: #60a5fa; }
.btn.stop {
  background: #3f1d24; border-color: #7f1d1d; color: #fca5a5;
  text-align: center; font-weight: 600;
}
.btn.stop:active { background: #dc2626; color: #fff; }
)rawliteral";

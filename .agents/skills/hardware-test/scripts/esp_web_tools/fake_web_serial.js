// Fake navigator.serial backed by serial_ws_bridge.py. Inject before the page
// loads (puppeteer evaluateOnNewDocument). Set window.__FAKE_SERIAL__ =
// {url, usbVendorId, usbProductId} first to override the defaults.
(() => {
  const cfg = Object.assign(
    { url: "ws://127.0.0.1:8765", usbVendorId: 0x303a, usbProductId: 0x1001 },
    window.__FAKE_SERIAL__ || {},
  );

  class FakePort extends EventTarget {
    constructor() {
      super();
      this._open = false;
      this._readable = null;
      this._writable = null;
      this._ctrl = null;
      this._acks = [];
      this._ws = null;
      this.connected = true;
    }
    getInfo() {
      return { usbVendorId: cfg.usbVendorId, usbProductId: cfg.usbProductId };
    }
    _connect() {
      if (this._ws && this._ws.readyState === WebSocket.OPEN) return Promise.resolve();
      // One connect at a time, so two calls never race for this._ws.
      this._connecting ??= this._openWs().finally(() => (this._connecting = null));
      return this._connecting;
    }
    async _openWs() {
      const ws = new WebSocket(cfg.url);
      ws.binaryType = "arraybuffer";
      await new Promise((res, rej) => {
        ws.onopen = res;
        ws.onerror = () => rej(new DOMException("bridge unreachable", "NetworkError"));
      });
      ws.onmessage = (ev) => {
        if (this._ws !== ws) return;
        if (typeof ev.data === "string") {
          const w = this._acks.shift();
          const r = JSON.parse(ev.data);
          if (w && r.error) w.rej(new DOMException(r.error, "NetworkError"));
          else if (w) w.res(r);
        } else if (this._ctrl) {
          try {
            this._ctrl.enqueue(new Uint8Array(ev.data));
          } catch (e) {
            console.warn(`fake serial dropped ${ev.data.byteLength} bytes: ${e}`);
          }
        } else {
          console.warn(`fake serial dropped ${ev.data.byteLength} bytes: no reader`);
        }
      };
      ws.onclose = () => {
        if (this._ws !== ws) return; // a superseded socket must not tear down the live one
        this._ws = null;
        for (const w of this._acks.splice(0)) w.rej(new DOMException("bridge disconnected", "NetworkError"));
        this._teardown(new DOMException("bridge disconnected", "NetworkError"));
        this.dispatchEvent(new Event("disconnect"));
      };
      if (this._ws && this._ws !== ws) this._ws.close();
      this._ws = ws;
    }
    _cmd(obj) {
      return new Promise((res, rej) => {
        if (!this._ws) return rej(new DOMException("bridge disconnected", "NetworkError"));
        this._acks.push({ res, rej });
        this._ws.send(JSON.stringify(obj));
      });
    }
    // Like Web Serial: a canceled/closed stream is replaced on next access while open.
    get readable() {
      if (!this._open) return null;
      if (!this._readable) {
        const self = this;
        this._readable = new ReadableStream({
          start(c) {
            self._ctrl = c;
          },
          cancel() {
            self._ctrl = null;
            self._readable = null;
          },
        });
      }
      return this._readable;
    }
    get writable() {
      if (!this._open) return null;
      if (!this._writable) {
        const self = this;
        this._writable = new WritableStream({
          write(chunk) {
            if (!self._ws || self._ws.readyState !== WebSocket.OPEN) throw new DOMException("closed", "NetworkError");
            self._ws.send(chunk instanceof Uint8Array ? chunk : new Uint8Array(chunk));
          },
          close() {
            self._writable = null;
          },
          abort() {
            self._writable = null;
          },
        });
      }
      return this._writable;
    }
    async open(opts = {}) {
      if (this._open) throw new DOMException("The port is already open.", "InvalidStateError");
      await this._connect();
      await this._cmd({ op: "open", baud: opts.baudRate });
      this._open = true;
    }
    _teardown(err) {
      this._open = false;
      if (this._ctrl) {
        try {
          if (err) this._ctrl.error(err);
          else this._ctrl.close();
        } catch (e) {}
      }
      this._ctrl = null;
      this._readable = null;
      this._writable = null;
    }
    async close() {
      if (!this._open) throw new DOMException("The port is already closed.", "InvalidStateError");
      this._teardown();
      if (this._ws) await this._cmd({ op: "close" });
    }
    async setSignals(s = {}) {
      const m = { op: "signals" };
      if ("dataTerminalReady" in s) m.dtr = !!s.dataTerminalReady;
      if ("requestToSend" in s) m.rts = !!s.requestToSend;
      if ("break" in s) m.brk = !!s.break;
      await this._cmd(m);
    }
    async getSignals() {
      return { dataCarrierDetect: false, clearToSend: false, ringIndicator: false, dataSetReady: false };
    }
    async forget() {}
    // Test helpers, not part of Web Serial.
    async _bridge(obj) {
      await this._connect();
      return this._cmd(obj);
    }
  }

  const port = new FakePort();
  const fakeSerial = new EventTarget();
  fakeSerial.requestPort = async () => port;
  fakeSerial.getPorts = async () => [port];
  Object.defineProperty(navigator, "serial", { value: fakeSerial, configurable: true });
  window.__fakePort = port;
})();

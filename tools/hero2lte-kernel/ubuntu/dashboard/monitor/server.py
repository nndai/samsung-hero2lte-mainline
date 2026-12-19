"""Laptop-only monitor. A single worker owns the USB serial session."""
import base64, gzip, json, mimetypes, os, re, secrets, sys, threading, time
from pathlib import Path
from http.server import BaseHTTPRequestHandler,ThreadingHTTPServer
import serial

HERE=Path(__file__).resolve().parent
DIST=HERE.parent/'dist-live'
PORT=4187
serial_port=os.getenv('SS7E_PORT','COM12')
last_view=0
latest=None
failure='Waiting for USB'
updated=0

class Session:
    def __init__(self):
        self.port=serial.Serial(serial_port,115200,timeout=.25,write_timeout=3)

    def call(self,cmd,timeout=12):
        key=secrets.token_hex(8)
        self.port.write((cmd+"; printf '\\n"+key+"_%d\\n' $?\n").encode())
        end=time.monotonic()+timeout
        buf=bytearray()
        while time.monotonic()<end and len(buf)<2000000:
            part=self.port.read(self.port.in_waiting or 1)
            if not part:
                self.port.write(b'\n')
                continue
            buf.extend(part)
            m=re.search(key.encode()+rb'_(\d+)\r?\n',buf)
            if m:
                if m[1]!=b'0': raise RuntimeError('Collector command failed')
                return buf.decode(errors='replace').replace('\r','')
        raise TimeoutError('USB timeout')

    def connect(self,agent=True):
        self.port.write(b'\n')
        hello=self.call('hostname; uname -r')
        if not re.search(r'ss7e-ubuntu\n[^\n]*hero2lte',hello):
            raise RuntimeError('Expected ss7e-ubuntu on hero2lte')
        result=self.call('mktemp -d /run/ss7e-monitor.XXXXXXXX')
        match=re.search(r'/run/ss7e-monitor\.(?!XXXXXXXX)[A-Za-z0-9]{8}', result)
        if not match: raise RuntimeError(repr(result[-300:]))
        self.folder=match[0]
        if not agent: return
        encoded=base64.b64encode(gzip.compress((HERE/'agent.py').read_bytes())).decode()
        for i in range(0,len(encoded),1800):
            self.call("printf %s "+encoded[i:i+1800]+" >> "+self.folder+"/data")
        self.call("base64 -d "+self.folder+"/data | gzip -d > "+self.folder+"/agent.py")

    def sample(self):
        data=self.call("python3 "+self.folder+"/agent.py",20)
        m=re.search(r'SS7EDATA:([a-zA-Z0-9+/=]+)',data)
        if not m: raise RuntimeError("Incomplete sample")
        return json.loads(gzip.decompress(base64.b64decode(m[1])))

    def close(self):
        try:
            if hasattr(self,'folder'):
                self.call('rm -f '+self.folder+'/data '+self.folder+'/agent.py && rmdir '+self.folder,2)
        finally:
            self.port.close()

def worker():
    global latest,failure,updated
    while True:
        if time.monotonic()-last_view>15:
            time.sleep(.4)
            continue
        session=None
        try:
            session=Session()
            session.connect()
            while time.monotonic()-last_view<15:
                latest=session.sample()
                updated=time.monotonic()
                failure=''
                time.sleep(4)
        except Exception as exc:
            failure=str(exc)[:100]
            time.sleep(2)
        finally:
            if session:
                try: session.close()
                except Exception: pass

class HTTP(BaseHTTPRequestHandler):
    def log_message(self,*args): pass
    def do_GET(self):
        global last_view
        if self.headers.get('Host') not in (f'127.0.0.1:{PORT}',f'localhost:{PORT}') or self.headers.get('Sec-Fetch-Site')=='cross-site':
            return self.send_error(403)
        path=self.path.split('?')[0]
        if path=='/api/snapshot':
            last_view=time.monotonic()
            data=json.dumps(dict(sample=latest,error=failure,age=round(last_view-updated,2))).encode()
            mime='application/json'
        else:
            f=(DIST/('index.html' if path=='/' else path[1:])).resolve()
            if not f.is_relative_to(DIST) or not f.is_file():return self.send_error(404)
            data=f.read_bytes()
            mime={'.js':'application/javascript','.svg':'image/svg+xml','.css':'text/css'}.get(f.suffix,mimetypes.guess_type(str(f))[0] or 'application/octet-stream')
        self.send_response(200)
        self.send_header('Content-Type',mime)
        self.send_header('Content-Length',str(len(data)))
        self.send_header('Cache-Control','no-store')
        self.send_header('Content-Security-Policy',"default-src 'self'; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'; object-src 'none'")
        self.end_headers()
        self.wfile.write(data)

if __name__=='__main__':
    if '--probe' in sys.argv:
        session=Session()
        try:
            session.connect()
            d=session.sample()
            print({k:d[k] for k in ['temp','cores','link','battery','services','oled','source']})
            print(len(d['events']),len(d['ps']),d['powerlog'][:1])
        finally: session.close()
    else:
        http=ThreadingHTTPServer(('127.0.0.1',PORT),HTTP)
        threading.Thread(target=worker,daemon=True).start()
        print(f'http://127.0.0.1:{PORT}',flush=True)
        http.serve_forever()

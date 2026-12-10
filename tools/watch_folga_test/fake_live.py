"""Servidor falso do Watch Live para o teste da folga do broadcaster.

Simula um host de "Stream ao vivo!" com lag e serve o stream como o wg-camp
(GET /spectate/stream/<sessao>?offset=N, cabecalho X-Status live/finished).

    python fake_live.py [--port 5071] [--seed 1] [--escala 1.0] [--fps 59.7] [--rede-ruim]

O host anda a --fps quadros/s (padrao 59,7: as partidas de 08/12 deram
59,1-59,6, e o RetroArch do broadcaster consome a 60,00) com um registro 0x12
por quadro e um chat a cada 300 quadros. Como o DLL do host, ele manda um lote a cada 300 ms com o que
jogou desde o anterior. Cada lote chega ao servidor 40-250 ms depois e, 1 vez
em 40, 1,5-3 s depois (um POST lento). Com --rede-ruim, 1 em 8 ainda chega
0,4-1 s depois (o servidor de producao e uma VM de 1 GB com 1 worker). Os lotes
chegam em ordem.

Roteiro (segundos desde o inicio do host, vezes --escala):
    0-80     normal
    80-200   lag: joga 0,4-1,4 s e trava 0,2-1,0 s (cerca de 60% da velocidade)
    200-320  normal de novo
    320      fim (X-Status: finished)

Escreve host_timeline.csv (epoca, quadros jogados pelo host, quadros no
servidor) a cada 0,1 s e inicio.txt com a epoca de inicio do host.
"""
import argparse
import random
import socketserver
import struct
import threading
import time
from http.server import BaseHTTPRequestHandler

BATCH_S = 0.3
GAME = b"Jogo de teste da folga"


def header():
    h = bytearray(400)
    h[0:4] = b"KRC1"
    h[4:4 + 15] = b"RetroArch teste"
    h[132:132 + len(GAME)] = GAME
    struct.pack_into("<iii", h, 260, int(time.time()), 1, 2)
    h[272:272 + 4] = b"host"
    h[304:304 + 9] = b"convidado"
    return bytes(h)


def frame_record(f):
    data = bytes(((f * 31 + i * 7) & 0xFF) for i in range(4))
    return b"\x12" + struct.pack("<h", len(data)) + data


def chat_record(f):
    return b"\x08host\x00" + ("[SYNC] teste janela %d" % (f // 300)).encode() + b"\x00"


class Host:
    def __init__(self, seed, escala, fps, rede_ruim):
        self.fps = fps
        self.rede_ruim = rede_ruim
        self.rng = random.Random(seed)
        self.k = escala
        self.lock = threading.Lock()
        self.data = bytearray(header())  # o que o servidor ja recebeu
        self.finished = False
        self.frames_played = 0
        self.frames_delivered = 0
        self.t0 = None

    def phase(self, t):
        k = self.k
        if t < 80 * k:
            return "normal"
        if t < 200 * k:
            return "lag"
        if t < 320 * k:
            return "normal"
        return "fim"

    def run(self):
        self.t0 = time.time()
        pending = []          # (hora_de_chegada, bytes, quadros)
        batch = bytearray()
        batch_frames = 0
        next_batch = self.t0 + BATCH_S
        f = 0
        next_frame = self.t0
        freeze_until = 0.0
        run_until = 0.0
        last_arrival = 0.0
        tl = open("host_timeline.csv", "w")
        tl.write("epoca,host,servidor\n")
        next_tl = self.t0
        while True:
            now = time.time()
            t = now - self.t0
            ph = self.phase(t)
            if ph == "fim":
                break
            # quadros do host
            if ph == "lag":
                if now >= run_until and now >= freeze_until:
                    freeze_until = now + self.rng.uniform(0.2, 1.0)
                    run_until = freeze_until + self.rng.uniform(0.4, 1.4)
            playing = not (ph == "lag" and now < freeze_until)
            if not playing:
                next_frame = now  # parado: nao acumula quadros atrasados
            while playing and next_frame <= now:
                batch += frame_record(f)
                batch_frames += 1
                if f % 300 == 299:
                    batch += chat_record(f)
                f += 1
                next_frame += 1.0 / self.fps
            # lote a cada 300 ms
            if now >= next_batch:
                if batch:
                    sorteio = self.rng.random()
                    if sorteio < 1 / 40:
                        delay = self.rng.uniform(1.5, 3.0)
                    elif self.rede_ruim and sorteio < 1 / 40 + 1 / 8:
                        delay = self.rng.uniform(0.4, 1.0)
                    else:
                        delay = self.rng.uniform(0.04, 0.25)
                    arrival = max(now + delay, last_arrival)  # em ordem
                    last_arrival = arrival
                    pending.append((arrival, bytes(batch), batch_frames))
                    batch = bytearray()
                    batch_frames = 0
                next_batch += BATCH_S
            # entregas
            with self.lock:
                self.frames_played = f
                while pending and pending[0][0] <= now:
                    _, b, n = pending.pop(0)
                    self.data += b
                    self.frames_delivered += n
            if now >= next_tl:
                tl.write("%.3f,%d,%d\n" % (now, self.frames_played, self.frames_delivered))
                tl.flush()
                next_tl += 0.1
            time.sleep(0.002)
        # o que faltava chega, e a sessao termina
        time.sleep(0.5)
        with self.lock:
            for _, b, n in pending:
                self.data += b
                self.frames_delivered += n
            if batch:
                self.data += batch
                self.frames_delivered += batch_frames
            self.finished = True
        tl.write("%.3f,%d,%d\n" % (time.time(), f, self.frames_delivered))
        tl.close()
        print("host: fim, %d quadros" % f, flush=True)


HOST = None


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, fmt, *args):
        pass

    def do_GET(self):
        if not self.path.startswith("/spectate/stream/"):
            print("GET inesperado:", self.path, flush=True)
            self.send_response(404)
            self.end_headers()
            return
        offset = 0
        if "offset=" in self.path:
            offset = int(self.path.split("offset=")[1].split("&")[0])
        with HOST.lock:
            body = bytes(HOST.data[offset:offset + 1024 * 1024])
            status = "finished" if HOST.finished else "live"
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("X-Status", status)
        self.send_header("X-Next-Offset", str(offset + len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)


class Server(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


def main():
    global HOST
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=5071)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--escala", type=float, default=1.0)
    ap.add_argument("--fps", type=float, default=59.7)
    ap.add_argument("--rede-ruim", action="store_true")
    a = ap.parse_args()
    HOST = Host(a.seed, a.escala, a.fps, a.rede_ruim)
    srv = Server(("127.0.0.1", a.port), Handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    th = threading.Thread(target=HOST.run)
    th.start()
    time.sleep(0.2)
    with open("inicio.txt", "w") as fh:
        fh.write("%.3f\n" % HOST.t0)
    print("host: inicio %.3f, porta %d" % (HOST.t0, a.port), flush=True)
    th.join()
    time.sleep(15)  # os espectadores terminam de ler
    srv.shutdown()


if __name__ == "__main__":
    main()

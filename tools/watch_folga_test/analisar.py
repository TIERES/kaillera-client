"""Resume as travadas de cada fake_emu por fase do roteiro do fake_live.py.

    python analisar.py [--escala 1.0] saida1.csv [saida2.csv ...]

Le inicio.txt (epoca de inicio do host) da pasta atual. Uma travada e uma
chamada ao kailleraModifyPlayValues que demorou mais de 20 ms (o emulador
parado: no YouTube, imagem congelada e silencio). "Segundos com engasgo" conta
os segundos de relogio em que houve pelo menos uma travada.
"""
import argparse
import csv


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--escala", type=float, default=1.0)
    ap.add_argument("saidas", nargs="+")
    a = ap.parse_args()
    t0 = float(open("inicio.txt").read().strip())
    k = a.escala
    fases = [
        ("normal (0-80 s)", 0, 80 * k),
        ("lag (80-200 s)", 80 * k, 200 * k),
        ("normal de novo (200-320 s)", 200 * k, 320 * k),
        ("  dos quais depois de 230 s", 230 * k, 330 * k),
        ("depois do fim do host", 320 * k, 1e9),
    ]
    for nome in a.saidas:
        linhas = list(csv.DictReader(open(nome)))
        print("== %s: %d travadas, %.1f s parado" % (
            nome, len(linhas), sum(float(r["travada_s"]) for r in linhas)))
        for fase, ini, fim in fases:
            rs = [r for r in linhas if ini <= float(r["epoca"]) - t0 < fim]
            sel = [float(r["travada_s"]) for r in rs]
            if not sel:
                print("   %-30s 0" % fase)
                continue
            segundos = set()
            for r in rs:
                e, d = float(r["epoca"]), float(r["travada_s"])
                segundos.update(range(int(e), int(e + d) + 1))
            curtas = sum(1 for s in sel if s < 0.1)
            print("   %-30s %4d travadas (%d < 0,1 s, %d >= 0,1 s), %6.1f s, maior %.1f s, %d segundos com engasgo" % (
                fase, len(sel), curtas, len(sel) - curtas, sum(sel), max(sel), len(segundos)))


if __name__ == "__main__":
    main()

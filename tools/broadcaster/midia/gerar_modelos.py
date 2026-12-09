"""Gera, a partir do youtubeP1P2.png do Walter, as pecas do overlay dos nicks que o agente do
broadcaster monta a cada partida (agent.ps1, New-OverlayKit):

  base2.png      o modelo de 2 jogadores sem os rotulos "P1"/"P2" (o agente escreve o numero certo
                 de cada lado: os lados acompanham a escolha de controles no jogo)
  base4.png      3-4 jogadores: duas barras centralizadas na altura do escudo, sem rotulos
  rotulo-1..4.png  o rotulo de cada jogador sobre o azul-marinho da barra: P1 e P2 recortados do
                 modelo do Walter, P3 e P4 escritos em Segoe UI Black (estreitada, com o degrade)

Uso: python gerar_modelos.py <youtubeP1P2.png> <pasta de saida> [--previa]
As posicoes (barras, caixas, rotulos) estao repetidas no agent.ps1 - mudou aqui, mude la.
"""
import os
import sys
from PIL import Image, ImageDraw, ImageFont

SRC, OUT = sys.argv[1], sys.argv[2]
FONTE = r"C:\Windows\Fonts\seguibl.ttf"

im = Image.open(SRC).convert("RGBA")
W, H = im.size
px = im.load()
BAR_Y0, BAR_Y1 = 243, 473          # linhas da barra (com o brilho fraco de cima); a barra "de verdade" comeca em 247
BOX_X0, BOX_X1 = 179, 834          # caixa clara da esquerda (a da direita: 1341..1993)
REF_COL = 172                      # coluna so de barra (borda, verde, azul-marinho)
LABEL_C = ((108, 356), (2063, 356))
GLIFO = ((65, 322, 152, 392), (2012, 321, 2116, 392))   # retangulo das letras do "P1" / "P2"
CAP_H, ESTREITA = 61, 0.87
# barras do modelo de 4: centralizadas na altura do escudo (contorno de 65 a 610)
DY = 218                           # a 2a barra encosta a borda escura na da 1a
TOP4 = round((65 + 610) / 2 - (225 + DY) / 2) - (247 - BAR_Y0)   # y do recorte (BAR_Y0) da barra de cima

bar = im.crop((0, BAR_Y0, W, BAR_Y1))
bh = bar.height
ref = bar.crop((REF_COL, 0, REF_COL + 1, bh))


def navy(y):
    """O azul-marinho da barra na linha y do modelo."""
    return px[REF_COL, y]


# --- rotulos ------------------------------------------------------------------------------
def rotulo_recortado(i):
    x0, y0, x1, y1 = GLIFO[i]
    return im.crop((x0, y0, x1, y1))


def rotulo_escrito(texto):
    x0, y0, x1, y1 = GLIFO[0]
    w, h = x1 - x0, y1 - y0
    fundo = Image.new("RGBA", (w, h))
    d = ImageDraw.Draw(fundo)
    for y in range(h):
        d.line([(0, y), (w, y)], fill=navy(y0 + y))
    f = ImageFont.truetype(FONTE, 100)
    dd = ImageDraw.Draw(Image.new("L", (1, 1)))
    a, b, c, e = dd.textbbox((0, 0), "P", font=f)
    f = ImageFont.truetype(FONTE, round(100 * CAP_H / (e - b)))
    a, b, c, e = dd.textbbox((0, 0), texto, font=f)
    tw, th = c - a + 4, e - b + 4
    mask = Image.new("L", (tw, th))
    ImageDraw.Draw(mask).text((2 - a, 2 - b), texto, font=f, fill=255)
    cor = Image.new("RGBA", (tw, th))
    for y in range(th):
        v = round(255 - 30 * y / (th - 1))
        ImageDraw.Draw(cor).line([(0, y), (tw, y)], fill=(v, v, min(255, v + 4), 255))
    cor.putalpha(mask)
    cor = cor.resize((round(tw * ESTREITA), th), Image.LANCZOS)
    cx, cy = LABEL_C[0][0] - x0, LABEL_C[0][1] - y0
    fundo.alpha_composite(cor, (round(cx - cor.width / 2), round(cy - cor.height / 2)))
    return fundo


rotulos = [rotulo_recortado(0), rotulo_recortado(1), rotulo_escrito("P3"), rotulo_escrito("P4")]


def apagar_rotulos(img, y_bar):
    """Pinta o azul-marinho por cima dos rotulos de uma barra cujo recorte comeca em y_bar."""
    d = ImageDraw.Draw(img)
    for (x0, y0, x1, y1) in GLIFO:
        for y in range(y0, y1):
            d.line([(x0, y - BAR_Y0 + y_bar), (x1 - 1, y - BAR_Y0 + y_bar)], fill=navy(y))


# --- base2: o modelo do Walter sem os rotulos -----------------------------------------------
base2 = im.copy()
apagar_rotulos(base2, BAR_Y0)

# --- base4 ---------------------------------------------------------------------------------
# barra limpa de ponta a ponta: as duas pontas do modelo (sem o escudo), o fim de cada caixa
# espelhado do comeco (o fim original encosta no "WE CAMP") e azul-marinho no meio
half = Image.new("RGBA", (W // 2 + 1, bh))
half.paste(bar.crop((0, 0, 600, bh)), (0, 0))
col = bar.crop((500, 0, 501, bh))
for x in range(600, BOX_X1 - 60):
    half.paste(col, (x, 0))
half.paste(bar.crop((BOX_X0 - 8, 0, BOX_X0 + 60, bh)).transpose(Image.FLIP_LEFT_RIGHT), (BOX_X1 - 60, 0))
for x in range(BOX_X1 + 8, half.width):
    half.paste(ref, (x, 0))
barra = Image.new("RGBA", (W, bh))
for x in range(W // 2 - 8, W // 2 + 8):
    barra.paste(ref, (x, 0))
barra.paste(half, (0, 0))
barra.paste(half.transpose(Image.FLIP_LEFT_RIGHT), (W - half.width + 3, 0))
apagar_rotulos(barra, 0)

# o escudo sozinho: fora das linhas da barra, o meio da imagem; nas linhas dela, do primeiro ao
# ultimo pixel que nao e barra (o escudo cobre a barra ali)
escudo = Image.new("RGBA", (W, H))
ep = escudo.load()
LIMIAR, CONTORNO = 150, 3          # sombras/brilho fracos ficam de fora; +3 px = o contorno preto
for y in range(H):
    if BAR_Y0 <= y < BAR_Y1:
        r = px[REF_COL, y]
        dif = lambda p: abs(p[0] - r[0]) + abs(p[1] - r[1]) + abs(p[2] - r[2]) + abs(p[3] - r[3])
        # 836 / 1338: logo depois do fim / antes do comeco das caixas (a borda delas nao e o escudo)
        x0 = next((x for x in range(BOX_X1 + 2, W // 2) if dif(px[x, y]) > LIMIAR), None)
        x1 = next((x for x in range(1338, W // 2, -1) if dif(px[x, y]) > LIMIAR), None)
        if x0 is None or x1 is None:
            continue
        x0, x1 = max(BOX_X1 + 2, x0 - CONTORNO), min(1338, x1 + CONTORNO)
    else:
        x0, x1 = 700, 1472
    for x in range(x0, x1 + 1):
        ep[x, y] = px[x, y]

base4 = Image.new("RGBA", (W, H))
base4.paste(barra, (0, TOP4 + DY))          # de baixo primeiro: a de cima cobre a borda dela
base4.alpha_composite(barra, (0, TOP4))
base4.alpha_composite(escudo)

os.makedirs(OUT, exist_ok=True)
base2.save(os.path.join(OUT, "base2.png"))
base4.save(os.path.join(OUT, "base4.png"))
for i, r in enumerate(rotulos):
    r.save(os.path.join(OUT, "rotulo-%d.png" % (i + 1)))
bar_top = (247, TOP4 + (247 - BAR_Y0), TOP4 + DY + (247 - BAR_Y0))
print("base4: barras (inicio da borda) em y =", bar_top[1], "e", bar_top[2], "| alpha bbox", base4.getchannel("A").getbbox())
print("base2: alpha bbox", base2.getchannel("A").getbbox())

if "--previa" in sys.argv:
    # o que o agente vai montar: rotulos e caixas vazias nas posicoes (fundo cinza)
    for nome, base, barras in (("previa-base2.png", base2, (247,)), ("previa-base4.png", base4, bar_top[1:])):
        p = Image.new("RGBA", (W, H), (40, 40, 40, 255))
        p.alpha_composite(base)
        for j, yb in enumerate(barras):
            for lado in (0, 1):
                n = 1 + lado + 2 * j
                r = rotulos[n - 1]
                cx, cy = LABEL_C[lado][0], yb + (LABEL_C[lado][1] - 247)
                p.alpha_composite(r, (round(cx - r.width / 2), round(cy - r.height / 2)))
        p.crop((0, 20, W, 690)).convert("RGB").save(os.path.join(OUT, nome))

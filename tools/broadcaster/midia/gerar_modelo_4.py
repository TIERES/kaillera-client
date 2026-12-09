"""Gera o modelo de 4 jogadores (youtubeP1P4.png) a partir do youtubeP1P2.png do Walter:
uma segunda barra igual logo abaixo da primeira (P3 a esquerda, P4 a direita), passando por
tras do escudo. Uso: python gerar_modelo_4.py <youtubeP1P2.png> <saida.png> [fonte.ttf]"""
import sys
from PIL import Image, ImageDraw, ImageFont

SRC, OUT = sys.argv[1], sys.argv[2]
FONTE = sys.argv[3] if len(sys.argv) > 3 else r"C:\Windows\Fonts\seguibl.ttf"

im = Image.open(SRC).convert("RGBA")
W, H = im.size
BAR_Y0, BAR_Y1 = 247, 472          # barra (borda escura de fora incluida)
BOX_X0, BOX_X1 = 179, 834          # caixa clara da esquerda
REF_COL = 172                      # coluna so de barra (borda, verde, azul-marinho)
DY = 218                           # a 2a barra encosta a borda escura na da 1a
LABEL_C = (108, 356)               # centro do "P1"; o "P2" e o espelho
CAP_H = 61                         # altura das letras do "P1" (y 326..387)

bar = im.crop((0, BAR_Y0, W, BAR_Y1))
bh = bar.height
half = Image.new("RGBA", (W // 2 + 1, bh))
half.paste(bar.crop((0, 0, 600, bh)), (0, 0))                 # tampa + "P1" + comeco da caixa
col = bar.crop((500, 0, 501, bh))                              # meio da caixa (so muda na vertical)
for x in range(600, BOX_X1 - 60):
    half.paste(col, (x, 0))
# fim da caixa = o comeco dela espelhado (o fim original encosta no "WE CAMP")
half.paste(bar.crop((BOX_X0 - 8, 0, BOX_X0 + 60, bh)).transpose(Image.FLIP_LEFT_RIGHT), (BOX_X1 - 60, 0))
ref = bar.crop((REF_COL, 0, REF_COL + 1, bh))                  # barra sem caixa ate o meio
for x in range(BOX_X1 + 8, half.width):
    half.paste(ref, (x, 0))


ESTREITA = 0.87                    # o "P2" do modelo tem 95 px; na Segoe UI Black, 109


def texto_rotulo(texto):
    """O rotulo como imagem: Segoe UI Black na altura do "P1", estreitada, com o degrade
    branco -> cinza claro das letras do modelo."""
    f = ImageFont.truetype(FONTE, 100)
    d = ImageDraw.Draw(Image.new("L", (1, 1)))
    x0, y0, x1, y1 = d.textbbox((0, 0), "P", font=f)
    f = ImageFont.truetype(FONTE, round(100 * CAP_H / (y1 - y0)))
    x0, y0, x1, y1 = d.textbbox((0, 0), texto, font=f)
    w, h = x1 - x0 + 4, y1 - y0 + 4
    mask = Image.new("L", (w, h))
    ImageDraw.Draw(mask).text((2 - x0, 2 - y0), texto, font=f, fill=255)
    cor = Image.new("RGBA", (w, h))
    for y in range(h):
        v = round(255 - 30 * y / (h - 1))
        ImageDraw.Draw(cor).line([(0, y), (w, y)], fill=(v, v, min(255, v + 4), 255))
    cor.putalpha(mask)
    return cor.resize((round(w * ESTREITA), h), Image.LANCZOS)


def rotulo(img, texto, cx):
    """Apaga o rotulo antigo (azul-marinho de cada linha por cima) e escreve o novo em cx."""
    d = ImageDraw.Draw(img)
    cy = LABEL_C[1] - BAR_Y0
    amostra = cx - 46 if cx < img.width / 2 else cx + 46
    for y in range(cy - 50, cy + 50):
        d.line([(cx - 48, y), (cx + 50, y)], fill=img.getpixel((amostra, y)))
    t = texto_rotulo(texto)
    img.alpha_composite(t, (round(cx - t.width / 2), round(cy - t.height / 2)))
    return img


esq = rotulo(half.copy(), "P3", LABEL_C[0])
espelho = half.transpose(Image.FLIP_LEFT_RIGHT)
dir_ = rotulo(espelho, "P4", espelho.width - 1 - LABEL_C[0])

segunda = Image.new("RGBA", (W, bh))
for x in range(W // 2 - 8, W // 2 + 8):                         # a emenda das duas metades
    segunda.paste(ref, (x, 0))
segunda.paste(esq, (0, 0))
segunda.paste(dir_, (W - dir_.width + 3, 0))   # +3: a caixa de cima da direita comeca em 1341

out = Image.new("RGBA", (W, H + DY))
out.paste(segunda, (0, BAR_Y0 + DY))
out.alpha_composite(im, (0, 0))      # a 1a barra e o escudo por cima da 2a
out.save(OUT)
print("modelo 4:", OUT, out.size, "alpha bbox", out.getchannel("A").getbbox())

# conferencia da fonte: "P1" original x "P1" escrito com a fonte escolhida
teste = half.copy()
rotulo(teste, "P1", LABEL_C[0])
cmp_ = Image.new("RGBA", (420, bh * 2 + 10), (40, 40, 40, 255))
cmp_.alpha_composite(bar.crop((0, 0, 420, bh)), (0, 0))
cmp_.alpha_composite(teste.crop((0, 0, 420, bh)), (0, bh + 10))
cmp_.save(OUT.replace(".png", "-fonte.png"))

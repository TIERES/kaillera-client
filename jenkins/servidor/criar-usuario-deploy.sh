#!/usr/bin/env bash
# Cria (ou atualiza) o usuario "deploy" no servidor kaillera para a Jenkins WE Camp, sem shell
# nem sudo geral:
#   - a chave dele so roda /usr/local/bin/wecamp-deploy-gate (receber, listar, limpar, publicar,
#     zips, site, broadcaster, novidades - veja o arquivo);
#   - o sudo dele so roda os 5 programas de /usr/local/sbin instalados aqui:
#       wecamp-publicar           atualizador do DLL/pacote (copias root dos publish_*.sh)
#       wecamp-deploy-site        deploy do wg-camp a partir de um commit do GitHub
#       wecamp-broadcaster-pacote publica o pacote do broadcaster aqui e o leva ao archive.org
#       wecamp-release-zips       zips do release: serve daqui e leva ao archive.org
#       wecamp-novidades          novidades da versao no card do RetroArch no site
#
# Uso (como root, com os arquivos desta pasta ao lado):
#   bash criar-usuario-deploy.sh ["<chave publica ssh-ed25519 ...>"]
# Sem a chave, mantem a que ja esta no authorized_keys. Rode de novo quando mudar algum arquivo
# desta pasta ou os publish_update.sh / publish_pacote.sh do wg-camp.
set -euo pipefail

AQUI="$(cd "$(dirname "$0")" && pwd)"
ORIGEM=/opt/arena17-downloads/deploy
LIB=/usr/local/lib/wecamp-deploy
SUDOERS=/etc/sudoers.d/wecamp-deploy
AUTH=/home/deploy/.ssh/authorized_keys

[ "$(id -u)" = 0 ] || { echo "rode como root" >&2; exit 1; }
for f in wecamp-deploy-gate wecamp-publicar wecamp-deploy-site wecamp-broadcaster-pacote wecamp-novidades \
         wecamp-broadcaster-envio.service wecamp-broadcaster-envio.timer \
         wecamp-release-zips wecamp-release-servidor wecamp-release-servidor.service \
         wecamp-release-envio.service wecamp-release-envio.timer; do
    [ -f "$AQUI/$f" ] || { echo "falta $AQUI/$f" >&2; exit 1; }
done

CHAVE="${1:-}"
if [ -z "$CHAVE" ] && [ -f "$AUTH" ]; then
    CHAVE=$(grep -oE 'ssh-ed25519 [A-Za-z0-9+/=]+( [A-Za-z0-9@._-]+)?' "$AUTH" | head -1 || true)
fi
[[ "$CHAVE" =~ ^ssh-ed25519\ [A-Za-z0-9+/=]+(\ [A-Za-z0-9@._-]+)?$ ]] || { echo "chave publica invalida ou ausente" >&2; exit 1; }

# ---------- usuario ----------
if ! id deploy >/dev/null 2>&1; then
    useradd -m -c 'Publicacao WE Camp (Jenkins)' -s /bin/bash deploy
    echo "usuario deploy criado"
fi
passwd -l deploy >/dev/null 2>&1 || true          # sem senha: so entra pela chave
install -d -o deploy -g deploy -m 750 /home/deploy/staging /home/deploy/staging/pacote-novos

# ---------- copias root: scripts de publicacao do wg-camp + esta pasta ----------
install -d -o root -g root -m 755 "$LIB" "$LIB/servidor"
# sem CR: uma copia feita no Windows (CRLF) quebra o bash ("set: pipefail\r: invalid option name")
for f in publish_update.sh publish_pacote.sh; do
    sed 's/\r$//' "$ORIGEM/$f" > "$LIB/$f.novo"
    chown root:root "$LIB/$f.novo"
    chmod 644 "$LIB/$f.novo"
    bash -n "$LIB/$f.novo"
    mv -f "$LIB/$f.novo" "$LIB/$f"
done
for f in "$AQUI"/*; do
    [ -f "$f" ] || continue
    sed 's/\r$//' "$f" > "$LIB/servidor/$(basename "$f").novo"
    chmod 644 "$LIB/servidor/$(basename "$f").novo"
    mv -f "$LIB/servidor/$(basename "$f").novo" "$LIB/servidor/$(basename "$f")"
done
rm -f "$LIB/criar-usuario-deploy.sh"   # versao antiga ficava aqui

instalar_bin() {   # <arquivo> <destino>
    sed 's/\r$//' "$LIB/servidor/$1" > "$2.novo"
    chown root:root "$2.novo"
    chmod 755 "$2.novo"
    mv -f "$2.novo" "$2"
}
instalar_bin wecamp-deploy-gate        /usr/local/bin/wecamp-deploy-gate
instalar_bin wecamp-publicar           /usr/local/sbin/wecamp-publicar
instalar_bin wecamp-deploy-site        /usr/local/sbin/wecamp-deploy-site
instalar_bin wecamp-broadcaster-pacote /usr/local/sbin/wecamp-broadcaster-pacote
instalar_bin wecamp-novidades          /usr/local/sbin/wecamp-novidades
instalar_bin wecamp-release-zips       /usr/local/sbin/wecamp-release-zips
instalar_bin wecamp-release-servidor   /usr/local/sbin/wecamp-release-servidor
python3 -c "import ast,sys; [ast.parse(open(p).read(), p) for p in sys.argv[1:]]" \
    /usr/local/sbin/wecamp-deploy-site /usr/local/sbin/wecamp-broadcaster-pacote /usr/local/sbin/wecamp-novidades \
    /usr/local/sbin/wecamp-release-zips /usr/local/sbin/wecamp-release-servidor
bash -n /usr/local/bin/wecamp-deploy-gate
bash -n /usr/local/sbin/wecamp-publicar

# ---------- envio do pacote do broadcaster e dos zips do release ao archive.org (timer, como arena17) ----------
install -d -o arena17 -g arena17 -m 755 /var/www/arena17/broadcaster
# O manifesto que os broadcasters leem: na primeira vez, o que esta no archive.org.
MANIFESTO=/var/www/arena17/broadcaster/broadcaster-light.json
if [ ! -f "$MANIFESTO" ]; then
    sudo -u arena17 curl -fsSL --retry 3 -o "$MANIFESTO.parcial" \
        https://archive.org/download/one-two-iso/broadcaster/broadcaster-light.json
    python3 -c 'import json,sys; json.load(open(sys.argv[1], encoding="utf-8-sig"))["versao"]' "$MANIFESTO.parcial"
    mv "$MANIFESTO.parcial" "$MANIFESTO"
fi
install -d -o arena17 -g arena17 -m 755 /var/www/arena17/release
for f in wecamp-broadcaster-envio.service wecamp-broadcaster-envio.timer wecamp-release-servidor.service \
         wecamp-release-envio.service wecamp-release-envio.timer; do
    install -o root -g root -m 644 "$LIB/servidor/$f" "/etc/systemd/system/$f"
done
restorecon /etc/systemd/system/wecamp-* 2>/dev/null || true
systemctl daemon-reload
systemctl enable --now wecamp-broadcaster-envio.timer wecamp-release-envio.timer
systemctl enable wecamp-release-servidor.service
systemctl restart wecamp-release-servidor.service

# ---------- sudoers (conferido pelo visudo antes de entrar) ----------
cat > "$SUDOERS.novo" <<'SUDO_EOF'
# Usuario da Jenkins WE Camp: so pode rodar estes 5 programas.
# Gerado por /usr/local/lib/wecamp-deploy/servidor/criar-usuario-deploy.sh
Defaults:deploy !requiretty
deploy ALL=(root) NOPASSWD: /usr/local/sbin/wecamp-publicar, /usr/local/sbin/wecamp-deploy-site, /usr/local/sbin/wecamp-broadcaster-pacote, /usr/local/sbin/wecamp-novidades, /usr/local/sbin/wecamp-release-zips
SUDO_EOF
chmod 440 "$SUDOERS.novo"
visudo -cf "$SUDOERS.novo" >/dev/null || { rm -f "$SUDOERS.novo"; echo "sudoers invalido; nada mudou no sudo" >&2; exit 1; }
mv -f "$SUDOERS.novo" "$SUDOERS"
visudo -c >/dev/null

# ---------- chave (dono root: o deploy nao consegue trocar) ----------
install -d -o root -g root -m 755 /home/deploy/.ssh
printf 'restrict,command="/usr/local/bin/wecamp-deploy-gate" %s\n' "$CHAVE" > "$AUTH.novo"
chown root:root "$AUTH.novo"
chmod 644 "$AUTH.novo"
mv -f "$AUTH.novo" "$AUTH"
restorecon -R /home/deploy/.ssh /home/deploy/staging /usr/local/bin/wecamp-deploy-gate /usr/local/sbin/wecamp-* \
    "$LIB" "$SUDOERS" 2>/dev/null || true

echo "pronto:"
for f in publish_update.sh publish_pacote.sh; do   # origem sem CR = copia root
    echo "$(sed 's/\r$//' "$ORIGEM/$f" | md5sum | cut -d' ' -f1)  $ORIGEM/$f (sem CR)"
    md5sum "$LIB/$f"
done
ls -l /usr/local/bin/wecamp-deploy-gate /usr/local/sbin/wecamp-* "$SUDOERS" "$AUTH"
sudo -l -U deploy | tail -2

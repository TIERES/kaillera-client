#!/bin/bash
# Troca a senha extra (basic_auth do Caddy, usuario tieres) de https://jenkins.wgs.dev.br
#   sudo jenkins-senha-extra.sh            -> gera uma senha aleatoria
#   ssh -t kaillera-vin sudo jenkins-senha-extra.sh --escolher   -> digita a sua (min. 12)
# O texto puro fica em /root/jenkins-senha-extra.txt; o Caddyfile so guarda o hash.
set -euo pipefail
ARQ=/root/jenkins-senha-extra.txt
CF=/etc/caddy/Caddyfile
umask 077

if [ "${1:-}" = "--escolher" ]; then
    read -r -s -p "Nova senha: " S1; echo
    read -r -s -p "De novo: " S2; echo
    [ "$S1" = "$S2" ] || { echo "As senhas nao conferem."; exit 1; }
    [ ${#S1} -ge 12 ] || { echo "Use pelo menos 12 caracteres."; exit 1; }
    printf '%s\n' "$S1" > "$ARQ.novo"
else
    openssl rand -base64 18 | tr -d '/+=' | cut -c1-20 > "$ARQ.novo"
fi

HASH=$(/usr/local/bin/caddy hash-password < "$ARQ.novo")
case "$HASH" in '$2'*) ;; *) echo "hash-password falhou"; rm -f "$ARQ.novo"; exit 1;; esac

cp -p "$CF" "$CF.antes-troca"
sed -i -E "s|^(\t+tieres )\\\$2[^ ]*$|\1$HASH|" "$CF"
if ! grep -qF "tieres $HASH" "$CF"; then
    cp -p "$CF.antes-troca" "$CF"; rm -f "$ARQ.novo"
    echo "Nao achei a linha do usuario tieres no Caddyfile; nada mudou."; exit 1
fi
if ! runuser -u caddy -- /usr/local/bin/caddy validate --adapter caddyfile --config "$CF" >/dev/null 2>&1; then
    cp -p "$CF.antes-troca" "$CF"; rm -f "$ARQ.novo"
    echo "Caddyfile invalido depois da troca; voltei o anterior."; exit 1
fi
systemctl reload caddy
mv "$ARQ.novo" "$ARQ"
rm -f "$CF.antes-troca"
if [ "${1:-}" = "--escolher" ]; then
    echo "Senha trocada."
else
    echo "Senha trocada. Nova senha (usuario tieres): $(cat "$ARQ")"
fi

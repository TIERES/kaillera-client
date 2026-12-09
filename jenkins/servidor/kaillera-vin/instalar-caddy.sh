#!/bin/bash
# Instala o Caddy no kaillera-vin como proxy HTTPS do Jenkins (jenkins.wgs.dev.br),
# que chega por um tunel SSH reverso do notebook do broadcaster em 127.0.0.1:18080.
# Roda como root. Binario em /tmp/caddy (copiado da producao, mesma versao).
set -euo pipefail

install -o root -g root -m 755 /tmp/caddy /usr/local/bin/caddy
rm -f /tmp/caddy
restorecon -v /usr/local/bin/caddy || true

getent group caddy >/dev/null || groupadd --system caddy
id caddy >/dev/null 2>&1 || useradd --system --gid caddy --home-dir /var/lib/caddy --shell /usr/sbin/nologin caddy
install -d -o caddy -g caddy -m 750 /var/lib/caddy /var/log/caddy
install -d -o root -g caddy -m 750 /etc/caddy

# Senha extra (antes do login do Jenkins). Gerada uma vez; texto puro so para o root.
if [ ! -s /root/jenkins-senha-extra.txt ]; then
    umask 077
    openssl rand -base64 18 | tr -d '/+=' | cut -c1-20 > /root/jenkins-senha-extra.txt
fi
HASH=$(/usr/local/bin/caddy hash-password < /root/jenkins-senha-extra.txt)
case "$HASH" in '$2'*) ;; *) echo "hash-password falhou: $HASH"; exit 1;; esac

cat > /etc/caddy/Caddyfile.novo <<EOF
{
	email admin@wgs.dev.br
}

# Jenkins do WE Camp, que roda no notebook do broadcaster. O notebook abre um
# tunel SSH reverso ate aqui (usuario jenkins-tunel, so 127.0.0.1:18080).
# Antes do login do Jenkins vem uma senha extra (basic_auth, usuario tieres,
# texto puro em /root/jenkins-senha-extra.txt). O cabecalho Authorization e
# apagado antes de repassar: senao o Jenkins tenta usar essa senha como login
# dele e responde 401.
jenkins.wgs.dev.br {
	route {
		basic_auth {
			tieres $HASH
		}
		request_header -Authorization
		reverse_proxy 127.0.0.1:18080
	}
	handle_errors 502 503 504 {
		respond "Jenkins fora do ar: o notebook do broadcaster esta desligado ou o tunel SSH caiu." 502
	}
	log {
		output file /var/log/caddy/jenkins.log {
			roll_size 10MiB
			roll_keep 5
		}
	}
}
EOF
/usr/local/bin/caddy validate --adapter caddyfile --config /etc/caddy/Caddyfile.novo
mv /etc/caddy/Caddyfile.novo /etc/caddy/Caddyfile
chown root:caddy /etc/caddy/Caddyfile
chmod 640 /etc/caddy/Caddyfile
restorecon -Rv /etc/caddy /var/lib/caddy /var/log/caddy || true

cat > /etc/systemd/system/caddy.service <<'EOF'
[Unit]
Description=Caddy web server (proxy HTTPS do Jenkins)
After=network-online.target
Wants=network-online.target

[Service]
Type=notify
User=caddy
Group=caddy
AmbientCapabilities=CAP_NET_BIND_SERVICE
CapabilityBoundingSet=CAP_NET_BIND_SERVICE
ExecStart=/usr/local/bin/caddy run --environ --config /etc/caddy/Caddyfile
ExecReload=/usr/local/bin/caddy reload --config /etc/caddy/Caddyfile --force
Restart=on-failure
RestartSec=5s
TimeoutStopSec=5s
LimitNOFILE=1048576
PrivateTmp=true
ProtectSystem=full
ReadWritePaths=/var/lib/caddy /var/log/caddy

[Install]
WantedBy=multi-user.target
EOF
restorecon -v /etc/systemd/system/caddy.service || true

firewall-cmd --permanent --add-service=http --add-service=https
firewall-cmd --reload

systemctl daemon-reload
systemctl enable --now caddy
sleep 3
systemctl is-active caddy

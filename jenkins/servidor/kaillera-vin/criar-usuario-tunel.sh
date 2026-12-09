#!/bin/bash
# Usuario jenkins-tunel no kaillera-vin: so pode abrir o tunel reverso
# 127.0.0.1:18080 (Jenkins do notebook do broadcaster). Sem shell, sem TTY,
# sem -L, sem agente/X11. A chave fica num authorized_keys do root.
# Uso (root): criar-usuario-tunel.sh "<chave publica ssh-ed25519 ...>"
set -euo pipefail
CHAVE="${1:?passe a chave publica}"
case "$CHAVE" in ssh-ed25519\ *) ;; *) echo "chave precisa ser ssh-ed25519"; exit 1;; esac

id jenkins-tunel >/dev/null 2>&1 || useradd --create-home --shell /sbin/nologin --comment "Tunel do Jenkins (notebook do broadcaster)" jenkins-tunel
passwd -l jenkins-tunel >/dev/null 2>&1 || true

install -d -o root -g root -m 755 /home/jenkins-tunel/.ssh
printf 'restrict,port-forwarding,permitlisten="18080" %s\n' "$CHAVE" > /home/jenkins-tunel/.ssh/authorized_keys.novo
chown root:root /home/jenkins-tunel/.ssh/authorized_keys.novo
chmod 644 /home/jenkins-tunel/.ssh/authorized_keys.novo
mv /home/jenkins-tunel/.ssh/authorized_keys.novo /home/jenkins-tunel/.ssh/authorized_keys
restorecon -Rv /home/jenkins-tunel/.ssh || true

cat > /etc/ssh/sshd_config.d/90-jenkins-tunel.conf.novo <<'EOF'
# Tunel reverso do Jenkins (notebook do broadcaster -> 127.0.0.1:18080).
# O Caddy (jenkins.wgs.dev.br) repassa para essa porta.
Match User jenkins-tunel
	AllowTcpForwarding remote
	PermitListen 18080
	PermitOpen none
	AllowAgentForwarding no
	AllowStreamLocalForwarding no
	X11Forwarding no
	PermitTTY no
	PermitUserRC no
	ForceCommand /sbin/nologin
	PasswordAuthentication no
	KbdInteractiveAuthentication no
	GSSAPIAuthentication no
	ClientAliveInterval 30
	ClientAliveCountMax 3
EOF
chmod 600 /etc/ssh/sshd_config.d/90-jenkins-tunel.conf.novo
mv /etc/ssh/sshd_config.d/90-jenkins-tunel.conf.novo /etc/ssh/sshd_config.d/90-jenkins-tunel.conf
restorecon -v /etc/ssh/sshd_config.d/90-jenkins-tunel.conf || true

# So recarrega se a config for valida (um erro aqui trancaria o SSH de todos).
sshd -t
systemctl reload sshd
echo ok

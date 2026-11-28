#!/usr/bin/env bash
set -euo pipefail

if [[ "${EUID}" -ne 0 ]]; then
    echo "Error: Please run this script with sudo: sudo $0 [deploy_user]" >&2
    exit 1
fi

DEPLOY_USER="${1:-${SUDO_USER:-}}"
if [[ -z "${DEPLOY_USER}" || "${DEPLOY_USER}" == "root" ]]; then
    echo "Usage: sudo $0 <deploy_user>" >&2
    echo "Specify the non-root SSH user that GitHub Actions uses to deploy." >&2
    exit 1
fi

if ! id "${DEPLOY_USER}" >/dev/null 2>&1; then
    echo "Error: User '${DEPLOY_USER}' does not exist." >&2
    exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SERVICE_SRC="${SCRIPT_DIR}/checkonlinebot.service"
if [[ ! -f "${SERVICE_SRC}" ]]; then
    echo "Error: Missing service file at ${SERVICE_SRC}" >&2
    exit 1
fi

echo "==> Installing runtime dependencies..."
export DEBIAN_FRONTEND=noninteractive
apt-get update
if apt-cache show libqt6core6t64 >/dev/null 2>&1; then
    QT_PACKAGES=(libqt6core6t64 libqt6network6t64)
else
    QT_PACKAGES=(libqt6core6 libqt6network6)
fi
apt-get install -y --no-install-recommends \
    ca-certificates \
    tzdata \
    openssl \
    "${QT_PACKAGES[@]}"

echo "==> Ensuring service user 'checkonlinebot' exists..."
if ! id checkonlinebot >/dev/null 2>&1; then
    useradd --system --no-create-home --shell /usr/sbin/nologin checkonlinebot
fi

echo "==> Preparing application directory /opt/checkonlinebot..."
install -d -m 0750 -o "${DEPLOY_USER}" -g checkonlinebot /opt/checkonlinebot

echo "==> Preparing environment config directory /etc/checkonlinebot..."
install -d -m 0750 -o root -g root /etc/checkonlinebot
if [[ ! -f /etc/checkonlinebot/bot.env ]]; then
    cat > /etc/checkonlinebot/bot.env <<'EOF'
# Telegram bot token from @BotFather (required)
TG_BOT_TOKEN=replace_with_your_token

# Optional settings
POPULARITY_API_KEY=
TG_CHANNEL_ID=
TG_TOPIC_ID=
SCHEDULE_TIME=21:00
HEALTH_PORT=0
EOF
    chmod 0600 /etc/checkonlinebot/bot.env
    chown root:root /etc/checkonlinebot/bot.env
    echo "Created placeholder /etc/checkonlinebot/bot.env (edit it with your real secrets)."
else
    echo "Existing /etc/checkonlinebot/bot.env preserved."
fi

echo "==> Configuring journald disk cap (100M)..."
install -d -m 0755 /etc/systemd/journald.conf.d
cat > /etc/systemd/journald.conf.d/checkonlinebot-size.conf <<'EOF'
[Journal]
SystemMaxUse=100M
EOF
systemctl restart systemd-journald

echo "==> Installing systemd unit checkonlinebot.service..."
install -m 0644 "${SERVICE_SRC}" /etc/systemd/system/checkonlinebot.service
systemctl daemon-reload
systemctl enable checkonlinebot

echo "==> Configuring limited passwordless sudo for '${DEPLOY_USER}'..."
SUDOERS_FILE="/etc/sudoers.d/checkonlinebot-deploy"
cat > "${SUDOERS_FILE}" <<EOF
${DEPLOY_USER} ALL=(root) NOPASSWD: /usr/bin/systemctl restart checkonlinebot, /usr/bin/systemctl is-active checkonlinebot, /usr/bin/systemctl status checkonlinebot
EOF
chmod 0440 "${SUDOERS_FILE}"
visudo -cf "${SUDOERS_FILE}"

cat <<'EOF'

Setup complete! Next steps:
  1. Put your real TG_BOT_TOKEN (and optional keys) into /etc/checkonlinebot/bot.env:
       sudo nano /etc/checkonlinebot/bot.env
  2. Deploy the CheckOnlineBot binary via GitHub Actions (or copy it manually to /opt/checkonlinebot/CheckOnlineBot and run: sudo systemctl start checkonlinebot).
  3. Check service status and logs:
       sudo systemctl status checkonlinebot
       sudo journalctl -u checkonlinebot -f
EOF

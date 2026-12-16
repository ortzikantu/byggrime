#!/bin/sh
set -eu

bashrc="${HOME}/.bashrc"
marker="# >>> byggrime local bin >>>"

if [ -f "$bashrc" ] && grep -qF "$marker" "$bashrc"; then
    exit 0
fi

if [ -f "$bashrc" ]; then
    backup="${bashrc}.byggrime.bak.$(date +%Y%m%d%H%M%S)"
    cp -p "$bashrc" "$backup"
    printf 'Backed up %s to %s\n' "$bashrc" "$backup"
fi

{
    printf '\n'
    printf '%s\n' "$marker"
    cat <<'EOF'
case ":$PATH:" in
    *":$HOME/.local/bin:"*) ;;
    *) export PATH="$HOME/.local/bin:$PATH" ;;
esac
# <<< byggrime local bin <<<
EOF
} >> "$bashrc"

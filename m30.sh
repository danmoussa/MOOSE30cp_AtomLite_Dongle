#!/usr/bin/env bash
# MOOSE30 helper: one command for the steps we used to type by hand.
#
#   ./m30.sh build        compile the Atom Lite firmware
#   ./m30.sh flash        build if needed, then flash the Atom Lite (115200 baud)
#   ./m30.sh hello        ask the Atom to identify itself
#   ./m30.sh stats        show the Atom's counters (stations, errors, audio)
#   ./m30.sh bench        USB link speed and loss test
#   ./m30.sh audio        play a spoken test clip out of the PCM5102A aux jack
#   ./m30.sh all          build + flash + hello + bench + stats
#   ./m30.sh push ["msg"] save everything to GitHub (creates the repo the first time)
#   ./m30.sh port         show which port the Atom is on
#
# The Atom's port is found automatically. To force one: M30_PORT=/dev/cu.usbserial-XXXX ./m30.sh hello
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
FIRMWARE="$ROOT/firmware"
HOST_TOOL="$ROOT/tools/moose30_host.py"
IDF_EXPORT="${IDF_PATH:-$HOME/esp/esp-idf}/export.sh"
REPO_NAME="${M30_REPO_NAME:-moose30}"

step() { printf '\n\033[1;34m==> %s\033[0m\n' "$*"; }
ok()   { printf '\033[1;32m✔ %s\033[0m\n' "$*"; }
fail() { printf '\033[1;31m✘ %s\033[0m\n' "$*" >&2; exit 1; }

load_idf() {
  if command -v idf.py >/dev/null 2>&1; then return; fi
  [ -f "$IDF_EXPORT" ] || fail "ESP-IDF not found at $IDF_EXPORT. Install it first (see README)."
  step "Loading ESP-IDF tools"
  # shellcheck disable=SC1090
  . "$IDF_EXPORT" >/dev/null
  command -v idf.py >/dev/null 2>&1 || fail "ESP-IDF did not load. Try: . $IDF_EXPORT"
}

find_port() {
  if [ -n "${M30_PORT:-}" ]; then echo "$M30_PORT"; return; fi
  local ports
  ports=$(ls /dev/cu.usbserial-* /dev/ttyUSB* 2>/dev/null || true)
  [ -n "$ports" ] || fail "No Atom Lite found. Plug it in with a data USB-C cable and try again."
  local count
  count=$(echo "$ports" | wc -l | tr -d ' ')
  if [ "$count" -gt 1 ]; then
    echo "More than one USB serial device found:" >&2
    echo "$ports" >&2
    echo "Using the first. To pick another: M30_PORT=<port> ./m30.sh ..." >&2
  fi
  echo "$ports" | head -1
}

host() {
  load_idf   # ESP-IDF's Python already has pyserial
  local port
  port=$(find_port)
  python "$HOST_TOOL" --port "$port" "$@"
}

cmd_build() {
  load_idf
  cd "$FIRMWARE"
  if ! grep -qs 'CONFIG_IDF_TARGET="esp32"' sdkconfig; then
    step "Setting target to esp32"
    idf.py set-target esp32
  fi
  step "Building firmware"
  idf.py build
  ok "Build complete"
}

cmd_flash() {
  cmd_build
  local port
  port=$(find_port)
  step "Flashing $port at 115200 baud"
  cd "$FIRMWARE"
  idf.py -p "$port" -b 115200 flash
  ok "Flashed. LED should go white, then blue."
  sleep 2
}

cmd_hello() { step "Asking the Atom to identify itself"; host hello; }
cmd_stats() { step "Atom counters"; host stats; }
cmd_bench() { step "USB link test"; host bench; }

cmd_audio() {
  local wav="$ROOT/tools/moose30test.wav"
  if [ ! -f "$wav" ]; then
    step "Making a test clip"
    local aiff="$ROOT/tools/moose30test.aiff"
    say -o "$aiff" "MOOSE 30 audio test. One, two, three, four, five."
    afconvert -f WAVE -d LEI16@48000 -c 2 "$aiff" "$wav"
    rm -f "$aiff"
  fi
  step "Playing the clip through the aux jack (LED turns magenta)"
  host play "$wav"
}

cmd_all() {
  cmd_flash
  cmd_hello
  cmd_bench
  cmd_stats
  ok "All checks ran"
}

cmd_push() {
  local msg="${1:-Update MOOSE30}"
  cd "$ROOT"
  command -v git >/dev/null 2>&1 || fail "git is missing. Run: xcode-select --install"

  if ! command -v gh >/dev/null 2>&1; then
    command -v brew >/dev/null 2>&1 || fail "Homebrew is missing. Install it from https://brew.sh"
    step "Installing the GitHub command-line tool"
    brew install gh
  fi
  if ! gh auth status >/dev/null 2>&1; then
    step "Sign in to GitHub (a browser window opens; paste the code it shows)"
    gh auth login --hostname github.com --git-protocol https --web
  fi
  gh auth setup-git >/dev/null 2>&1 || true

  if [ ! -f .gitignore ]; then
    cat > .gitignore <<'GITIGNORE'
# ESP-IDF build output and generated config
firmware/build/
firmware/sdkconfig
firmware/sdkconfig.old
firmware/managed_components/

# Test clips and Python caches
tools/moose30test.wav
__pycache__/
*.pyc

# PC test binaries
tests/*.out
tests/test_codec
tests/fuzz_codec

.DS_Store
GITIGNORE
  fi
  if [ ! -d .git ]; then
    step "Starting a git repository here"
    git init -q -b main
  fi
  if ! git config user.name >/dev/null; then
    git config user.name "$(gh api user -q '.name // .login')"
  fi
  if ! git config user.email >/dev/null; then
    git config user.email "$(gh api user -q '.id')+$(gh api user -q '.login')@users.noreply.github.com"
  fi

  git add -A
  if git diff --cached --quiet; then
    echo "Nothing new to commit."
  else
    git commit -q -m "$msg"
    ok "Saved: $msg"
  fi

  if ! git remote get-url origin >/dev/null 2>&1; then
    local user
    user=$(gh api user -q .login)
    if gh repo view "$user/$REPO_NAME" >/dev/null 2>&1; then
      git remote add origin "https://github.com/$user/$REPO_NAME.git"
    else
      step "Creating private repo github.com/$user/$REPO_NAME"
      gh repo create "$user/$REPO_NAME" --private --source . --remote origin
    fi
  fi

  step "Pushing to GitHub"
  git push -u origin "$(git branch --show-current)"
  ok "On GitHub: $(git remote get-url origin | sed 's/\.git$//')"
}

cmd_port() { find_port; }

usage() { sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'; }

case "${1:-}" in
  build) cmd_build ;;
  flash) cmd_flash ;;
  hello) cmd_hello ;;
  stats) cmd_stats ;;
  bench) cmd_bench ;;
  audio) cmd_audio ;;
  all)   cmd_all ;;
  push)  shift; cmd_push "${1:-}" ;;
  port)  cmd_port ;;
  *)     usage ;;
esac

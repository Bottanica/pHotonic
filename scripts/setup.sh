#!/usr/bin/env bash
# scripts/setup.sh
# ─────────────────────────────────────────────────────────────────────────────
# One-shot dev environment setup for pHotonic.
# Installs arduino-cli, the rp2040 board platform (earlephilhower), and every
# library listed in ../sketch.yaml — so sketch.yaml is the single source of
# truth for libraries.
#
# Usage:
#   bash scripts/setup.sh
#   bash scripts/setup.sh --no-libs   # skip library install (platform only)
# ─────────────────────────────────────────────────────────────────────────────

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SKETCH_YAML="$REPO_ROOT/sketch.yaml"
BINDIR="${HOME}/.local/bin"
BOARD_URL="https://github.com/earlephilhower/arduino-pico/releases/download/global/package_rp2040_index.json"
FQBN="rp2040:rp2040"
INSTALL_LIBS=true

# ── Parse flags ──────────────────────────────────────────────────────────────
for arg in "$@"; do
    case "$arg" in
        --no-libs) INSTALL_LIBS=false ;;
        *) echo "Unknown argument: $arg"; exit 1 ;;
    esac
done

# ── Helpers ───────────────────────────────────────────────────────────────────
info()    { echo -e "\033[1;34m[setup]\033[0m $*"; }
success() { echo -e "\033[1;32m[setup]\033[0m $*"; }
warn()    { echo -e "\033[1;33m[setup]\033[0m $*"; }
die()     { echo -e "\033[1;31m[setup]\033[0m $*" >&2; exit 1; }

require_binary() {
    command -v "$1" &>/dev/null || die "'$1' is required but not installed. Install it and retry."
}

# ── 1. Prerequisites ──────────────────────────────────────────────────────────
require_binary curl
require_binary python3   # used to parse sketch.yaml without a YAML CLI dep

# ── 2. Install arduino-cli if not present ────────────────────────────────────
if command -v arduino-cli &>/dev/null; then
    ACLI_VER=$(arduino-cli version | awk '{print $3}')
    info "arduino-cli already installed (${ACLI_VER}), skipping download."
else
    info "Installing arduino-cli to ${BINDIR} …"
    mkdir -p "$BINDIR"
    curl -fsSL https://raw.githubusercontent.com/arduino/arduino-cli/master/install.sh \
        | BINDIR="$BINDIR" sh
    # Re-check after install
    command -v arduino-cli &>/dev/null \
        || die "arduino-cli install failed. Make sure ${BINDIR} is on your PATH."
    success "arduino-cli installed."
fi

# ── 3. Configure board manager URL ───────────────────────────────────────────
info "Configuring board manager URL …"
# Init config if it doesn't exist (ignore error if it does)
arduino-cli config init 2>/dev/null || true

EXISTING_URLS=$(arduino-cli config get board_manager.additional_urls 2>/dev/null || echo "")
if echo "$EXISTING_URLS" | grep -qF "$BOARD_URL"; then
    info "Board manager URL already configured."
else
    arduino-cli config add board_manager.additional_urls "$BOARD_URL"
    success "Board manager URL added."
fi

# ── 4. Update index and install the rp2040 platform ─────────────────────────
info "Updating board index …"
arduino-cli core update-index

info "Installing platform ${FQBN} …"
arduino-cli core install "${FQBN}"
success "Platform ${FQBN} ready."

# ── 5. Install libraries from sketch.yaml ────────────────────────────────────
if [ "$INSTALL_LIBS" = false ]; then
    warn "Skipping library install (--no-libs)."
else
    if [ ! -f "$SKETCH_YAML" ]; then
        warn "sketch.yaml not found at ${SKETCH_YAML} — skipping library install."
    else
        # Parse library names from sketch.yaml using Python (no extra deps)
        # Matches lines of the form:  - name: Some Library Name
        LIBS=$(SKETCH_YAML="$SKETCH_YAML" python3 - <<'PYEOF'
import sys, re, os

with open(os.environ["SKETCH_YAML"]) as f:
    content = f.read()

# Extract everything inside the first `libraries:` block
libs_block = re.search(r'libraries:\s*\n((?:(?:\s+#[^\n]*)?\n|\s+-.*\n)+)', content)
if not libs_block:
    sys.exit(0)

for line in libs_block.group(1).splitlines():
    m = re.match(r'\s*-\s+name:\s+(.+)', line)
    if m:
        print(m.group(1).strip())
PYEOF
)

        if [ -z "$LIBS" ]; then
            warn "No libraries found in sketch.yaml."
        else
            info "Installing libraries from sketch.yaml:"
            while IFS= read -r lib; do
                echo "  • $lib"
            done <<< "$LIBS"

            # Build a single arduino-cli lib install call with all lib names
            LIB_ARGS=()
            while IFS= read -r lib; do
                LIB_ARGS+=("$lib")
            done <<< "$LIBS"

            # Adafruit BusIO is a hidden dependency — ensure it's present
            LIB_ARGS+=("Adafruit BusIO")

            arduino-cli lib install "${LIB_ARGS[@]}"
            success "Libraries installed."
        fi
    fi
fi

# ── 6. Done ───────────────────────────────────────────────────────────────────
success "──────────────────────────────────────────────"
success "Setup complete! You can now build with:"
success "  arduino-cli compile --fqbn rp2040:rp2040:rpipicow ."
success "Or use the VS Code task: Terminal → Run Task → Arduino: Build"
success "──────────────────────────────────────────────"

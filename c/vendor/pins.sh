# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# Sourced by c/vendor/build*.sh. pinned_source <name> makes sure the
# vendored source <name> from c/vendor/pins.txt is present and checked
# out at exactly its pinned commit, or exits non-zero:
#
#   - in a git checkout of pigeon, the submodule gitlink must equal the
#     pin (so pins.txt cannot drift from what git records), and the
#     submodule is initialised if it is empty;
#   - outside one (a Docker build context has no .git), the source is
#     fetched by its pinned commit from the upstream URL;
#   - either way, the checked-out HEAD must be the pinned commit and no
#     tracked file may differ from it (nested submodules aside).
#
# PIGEON_PINS overrides the table (used only to show the check failing).

PINS_VENDOR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PINS_ROOT="$(cd "$PINS_VENDOR/../.." && pwd)"
PINS_FILE="${PIGEON_PINS:-$PINS_VENDOR/pins.txt}"

# pin_row <name>: prints "path version commit url" for <name>.
pin_row() {
    local row
    row="$(awk -v n="$1" '$1 == n { print $2, $3, $4, $5 }' "$PINS_FILE")"
    if [[ -z "$row" ]]; then
        echo "error: $1 has no row in $PINS_FILE" >&2
        return 1
    fi
    printf '%s\n' "$row"
}

# pinned_source <name>: prints the absolute source directory.
pinned_source() {
    local name="$1" row path version commit url
    row="$(pin_row "$name")" || exit 1
    read -r path version commit url <<<"$row"
    if [[ ! "$commit" =~ ^[0-9a-f]{40}$ ]]; then
        echo "error: pin for $name is not a full commit hash: $commit" >&2
        exit 1
    fi
    local src="$PINS_ROOT/$path"

    if git -C "$PINS_ROOT" rev-parse --is-inside-work-tree >/dev/null 2>&1 \
        && [[ "$(git -C "$PINS_ROOT" rev-parse --show-toplevel)" == "$PINS_ROOT" ]]; then
        # The index's gitlink: what `git add` of the submodule recorded.
        local gitlink
        gitlink="$(git -C "$PINS_ROOT" ls-files -s -- "$path" | awk '$1 == "160000" { print $2 }')"
        if [[ "$gitlink" != "$commit" ]]; then
            echo "error: $name: submodule gitlink ${gitlink:-<none>} != pin $commit ($PINS_FILE)" >&2
            exit 1
        fi
        if [[ ! -e "$src/.git" ]]; then
            git -C "$PINS_ROOT" submodule update --init -- "$path" >&2
        fi
    elif [[ ! -e "$src/.git" ]]; then
        echo "==> Fetching $name $version ($commit) from $url" >&2
        rm -rf "$src"
        mkdir -p "$src"
        git -C "$src" init -q
        git -C "$src" fetch -q --depth 1 "$url" "$commit"
        git -C "$src" checkout -q --detach FETCH_HEAD
    fi

    local head
    head="$(git -C "$src" rev-parse HEAD 2>/dev/null || true)"
    if [[ "$head" != "$commit" ]]; then
        echo "error: $name: checked out ${head:-<nothing>}, pinned $commit ($version)" >&2
        exit 1
    fi
    # Nested submodules (ngtcp2's test frameworks) are not built.
    if ! git -C "$src" diff --quiet --ignore-submodules HEAD --; then
        echo "error: $name: tracked files differ from the pinned commit $commit:" >&2
        git -C "$src" diff --stat --ignore-submodules HEAD -- >&2
        exit 1
    fi
    echo "==> $name $version verified at $commit" >&2
    printf '%s\n' "$src"
}

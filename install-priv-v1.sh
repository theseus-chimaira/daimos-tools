# POSIX shell installation-only privilege helpers, v1.
# Source after setting the installation prefix. Never elevate a build.
# PDP10_INSTALL_PRIV=auto|always|never; DOAS and SUDO accept command
# names and fixed options (word splitting only, no eval).

p10_path_writable()
{
    p10_path=$1
    # A missing destination inherits the access of its nearest parent.
    while [ ! -e "$p10_path" ] && [ ! -L "$p10_path" ]; do
        p10_parent=$(dirname "$p10_path")
        [ "$p10_parent" != "$p10_path" ] || return 1
        p10_path=$p10_parent
    done
    if [ -d "$p10_path" ]; then
        [ -w "$p10_path" ] && [ -x "$p10_path" ]
    elif [ -L "$p10_path" ]; then
        [ -w "$(dirname "$p10_path")" ] && [ -x "$(dirname "$p10_path")" ]
    else
        [ -w "$p10_path" ] && [ -w "$(dirname "$p10_path")" ] &&
            [ -x "$(dirname "$p10_path")" ]
    fi
}

p10_has_command()
{
    set -- $1
    [ "$#" -gt 0 ] && command -v "$1" >/dev/null 2>&1
}

p10_install_select()
{
    p10_elevate=
    p10_need=no
    case "${PDP10_INSTALL_PRIV:-auto}" in
        auto)
            for p10_dest do
                if ! p10_path_writable "$p10_dest"; then
                    p10_need=yes
                    break
                fi
            done ;;
        always) p10_need=yes ;;
        never)
            for p10_dest do
                if ! p10_path_writable "$p10_dest"; then
                    printf 'Installation destination is not writable: %s\n' "$p10_dest" >&2
                    return 1
                fi
            done ;;
        *) echo "PDP10_INSTALL_PRIV must be auto, always or never" >&2
           return 2 ;;
    esac
    [ "$p10_need" = yes ] && [ "$(id -u)" != 0 ] || return 0
    p10_doas=${DOAS-doas}
    p10_sudo=${SUDO-sudo}
    # Prefer doas, but use sudo if only sudo is authorized. Do not retry
    # a failed installation command with a different privilege provider.
    if p10_has_command "$p10_doas" && $p10_doas -n true 2>/dev/null; then
        p10_elevate="$p10_doas -n"
    elif p10_has_command "$p10_sudo" && $p10_sudo -n true 2>/dev/null; then
        p10_elevate="$p10_sudo -n"
    elif p10_has_command "$p10_doas" && $p10_doas true; then
        p10_elevate=$p10_doas
    elif p10_has_command "$p10_sudo" && $p10_sudo true; then
        p10_elevate=$p10_sudo
    else
        echo "Installation requires authorized doas or sudo" >&2
        return 1
    fi
    printf 'Installation privilege: %s\n' "$p10_elevate" >&2
}

p10_install_run()
{
    if [ -n "${p10_elevate:-}" ]; then
        $p10_elevate "$@"
    else
        "$@"
    fi
}

p10_install_bin()
{
    p10_bin_dir=$PDP10_PREFIX/bin
    p10_install_select "$p10_bin_dir" "$p10_bin_dir/$2"
    # Replace atomically rather than changing a hardlinked prior binary.
    p10_install_run sh -eu -c '
        mkdir -p "$1"
        tmp=$(mktemp "$1/.$3-v1.XXXXXXXX")
        trap '\''rm -f "$tmp"'\'' EXIT HUP INT TERM
        install -m 755 "$2" "$tmp"
        mv -f "$tmp" "$1/$3"
    ' sh "$p10_bin_dir" "$1" "$2"
}

# Publish a fully prepared, unprivileged snapshot; the alias is switched
# atomically after copying. Python is already needed by snapshot callers.
p10_install_snapshot()
{
    p10_share=$PDP10_PREFIX/share
    # Snapshot aliases are replaced, so only their parent needs writing.
    p10_install_select "$p10_share"
    p10_install_run python3 - "$1" "$p10_share" "$2" <<'PY'
import os, shutil, sys, tempfile
from pathlib import Path
src, share = map(Path, sys.argv[1:3])
alias = share / sys.argv[3]
share.mkdir(parents=True, exist_ok=True)
if alias.exists() and not alias.is_symlink():
    raise SystemExit("refusing to replace non-symlink " + str(alias))
dest = Path(tempfile.mkdtemp(prefix=sys.argv[3] + "-v1.", dir=share))
try:
    shutil.copytree(src, dest, dirs_exist_ok=True, symlinks=True)
    dest.chmod(0o755)
    with tempfile.TemporaryDirectory(prefix=".snapshot-alias-v1.", dir=share) as tmp:
        link = Path(tmp) / "link"
        link.symlink_to(dest.name)
        os.replace(link, alias)
except BaseException:
    shutil.rmtree(dest)
    raise
print("Installed source snapshot:", dest)
PY
}

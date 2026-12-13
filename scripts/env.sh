# Sourced by the build scripts (sh, bash, zsh). Reads ../local.env without
# overriding values already set in the environment; relative paths in it
# are resolved from its own directory.
gpuinfo_repo=$(CDPATH= cd -- "$(dirname -- "${gpuinfo_script:-$0}")/.." && pwd)
gpuinfo_env_file="$gpuinfo_repo/local.env"
if [ -f "$gpuinfo_env_file" ]; then
  while IFS= read -r gpuinfo_line || [ -n "$gpuinfo_line" ]; do
    case "$gpuinfo_line" in ''|'#'*) continue ;; esac
    gpuinfo_key=${gpuinfo_line%%=*}
    gpuinfo_val=${gpuinfo_line#*=}
    gpuinfo_val=${gpuinfo_val#\"}; gpuinfo_val=${gpuinfo_val%\"}
    case "$gpuinfo_key" in GPUINFO_*) ;; *) continue ;; esac
    eval "gpuinfo_cur=\${$gpuinfo_key-}"
    [ -n "$gpuinfo_cur" ] && continue
    case "$gpuinfo_val" in ''|/*) ;; *) gpuinfo_val="$gpuinfo_repo/$gpuinfo_val" ;; esac
    eval "$gpuinfo_key=\$gpuinfo_val"
    export "$gpuinfo_key"
  done < "$gpuinfo_env_file"
fi

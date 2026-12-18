# rozOS SDK — put the kit's programs on PATH:   source rozos-env.sh   (or  . ./rozos-env.sh)
ROZOS_SDK=$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)
export ROZOS_SDK
case ":$PATH:" in *":$ROZOS_SDK/bin:"*) ;; *) export PATH="$ROZOS_SDK/bin:$PATH" ;; esac
echo "rozOS SDK: $ROZOS_SDK  (x86_64-rozos-gcc, x86_64-rozos-g++)"

#!/usr/bin/env bash
# xStarbound interactive build script for Linux.
#
# Asks a few questions (compiler, memory allocator, what to build, where Starbound is installed),
# then configures, builds and optionally installs xStarbound with CMake. It's the Linux counterpart
# to `scripts/windows/build.bat` and follows the build steps in the README's «Building» section.
#
# Usage:
#   scripts/linux/build.sh              # interactive
#   scripts/linux/build.sh --defaults   # accept every default without asking (see the env vars below)
#   scripts/linux/build.sh --dry-run    # ask the questions, print the commands, run nothing
#
# Every answer can be pre-filled with an environment variable, which then becomes the prompt's default
# (and the answer with `--defaults`):
#   XSB_TARGET=full|server   XSB_COMPILER=clang|gcc   XSB_ALLOCATOR=rpmalloc|jemalloc|mimalloc|system
#   XSB_DEPS=system|vcpkg    XSB_BUILD_TYPE=Release|RelWithDebInfo|Debug
#   XSB_STEAM=y|n  XSB_DISCORD=y|n  XSB_QT_TOOLS=y|n  XSB_STATIC_LIBSTDCXX=y|n
#   XSB_DISCORD_APP_ID=<number>     (Discord application ID for Rich Presence; default 1581695058623594530)
#   SB_INSTALL=/path/to/Starbound   (fills in `${sbInstall}`; set to "none" to skip installing)
#   VCPKG_ROOT=/path/to/vcpkg       (only for vcpkg builds; defaults to ~/.local/opt/vcpkg)

set -euo pipefail

# --- Command line ------------------------------------------------------------------------------------

dryRun=no
useDefaults=no
for arg in "$@"; do
  case "$arg" in
    --dry-run) dryRun=yes ;;
    --defaults | -y | --yes) useDefaults=yes ;;
    -h | --help)
      sed -n '2,/^$/p' "$0" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *)
      echo "Unknown option: $arg (try --help)" >&2
      exit 2
      ;;
  esac
done

# Always work from the repository root, wherever the script was started from.
cd "$(dirname "$(realpath "$0")")/../.."
srcDir="$(pwd)"

# --- Output helpers ----------------------------------------------------------------------------------

if [ -t 1 ]; then
  bold=$'\e[1m'; dim=$'\e[2m'; red=$'\e[31m'; green=$'\e[32m'; yellow=$'\e[33m'; cyan=$'\e[36m'; reset=$'\e[0m'
else
  bold=''; dim=''; red=''; green=''; yellow=''; cyan=''; reset=''
fi

info() { printf '%s[xStarbound::Build]%s %s\n' "$cyan" "$reset" "$*"; }
warn() { printf '%s[xStarbound::Build] Warning:%s %s\n' "$yellow" "$reset" "$*" >&2; }
die() {
  printf '%s[xStarbound::Build] Error:%s %s\n' "$red" "$reset" "$*" >&2
  exit 1
}

# Print a command in a copy-pasteable form, then run it (unless this is a dry run).
run() {
  printf '%s$' "$dim"
  printf ' %q' "$@"
  printf '%s\n' "$reset"
  if [ "$dryRun" = no ]; then
    "$@"
  fi
}

# --- Prompt helpers ----------------------------------------------------------------------------------

# Read one line from the user. With --defaults, or when stdin has run out, the default is used.
readAnswer() { # readAnswer <prompt> <default> -> sets $REPLY
  local prompt="$1" default="$2"
  if [ "$useDefaults" = yes ]; then
    REPLY="$default"
    printf '%s %s\n' "$prompt" "$default"
    return
  fi
  if ! read -r -p "$prompt " REPLY; then
    # Input ran out (e.g. piped answers): take defaults from here on, and fail instead of re-asking.
    REPLY=''
    useDefaults=yes
    echo
  fi
  [ -n "$REPLY" ] || REPLY="$default"
}

# Multiple choice. Accepts the option's number or its name (case-insensitive).
askChoice() { # askChoice <var> <question> <default> <option>... ; option is "value|description"
  local var="$1" question="$2" default="$3"
  shift 3
  local options=("$@") i value desc defaultNum=1

  echo
  printf '%s%s%s\n' "$bold" "$question" "$reset"
  for i in "${!options[@]}"; do
    value="${options[$i]%%|*}"
    desc="${options[$i]#*|}"
    [ "$value" = "$default" ] && defaultNum=$((i + 1))
    printf '  %d) %-15s %s%s%s\n' $((i + 1)) "$value" "$dim" "$desc" "$reset"
  done

  while true; do
    readAnswer "Choose [1-${#options[@]}, default $defaultNum]:" "$defaultNum"
    local answer="${REPLY,,}"
    for i in "${!options[@]}"; do
      value="${options[$i]%%|*}"
      if [ "$answer" = "$((i + 1))" ] || [ "$answer" = "${value,,}" ]; then
        printf -v "$var" '%s' "$value"
        return
      fi
    done
    warn "'$REPLY' isn't one of the options."
    [ "$useDefaults" = no ] || die "Invalid preset value for: $question"
  done
}

askYesNo() { # askYesNo <var> <question> <default y|n> -> sets <var> to ON or OFF (CMake style)
  local var="$1" question="$2" default="${3,,}" hint
  [ "$default" = y ] && hint="Y/n" || hint="y/N"
  echo
  while true; do
    readAnswer "${bold}${question}${reset} [$hint]:" "$default"
    case "${REPLY,,}" in
      y | yes | on | 1) printf -v "$var" ON; return ;;
      n | no | off | 0) printf -v "$var" OFF; return ;;
      *) warn "Please answer y or n." ;;
    esac
    [ "$useDefaults" = no ] || die "Invalid preset value for: $question"
  done
}

# --- Environment checks ------------------------------------------------------------------------------

[ "$(uname -s)" = Linux ] || die "This script is for Linux. On Windows, use scripts/windows/build.bat."
command -v cmake >/dev/null || die "CMake isn't installed. See the README's «Building» section for the packages to install."

case "$(uname -m)" in
  x86_64 | amd64) arch=x86_64 ;;
  i?86) arch=i386 ;;
  aarch64 | arm64) arch=aarch64 ;;
  *) die "Unsupported CPU architecture: $(uname -m)" ;;
esac

if command -v ninja >/dev/null; then
  generator="Ninja"
else
  generator="Unix Makefiles"
  warn "Ninja isn't installed, falling back to Make. Install ninja-build for faster builds."
fi

echo "${bold}xStarbound build script${reset} ${dim}(source: $srcDir)${reset}"
[ "$dryRun" = no ] || info "Dry run: commands are printed, not run."

# --- Questions ---------------------------------------------------------------------------------------

# 1. What to build. Server-only skips the client, SDL and all GUI dependencies (STAR_BUILD_GUI=OFF).
askChoice target "What do you want to build?" "${XSB_TARGET:-full}" \
  "full|xClient, xServer and tools" \
  "server|xServer and tools only (no client, for dedicated servers)"

# 2. Compiler. CMake picks it up from CC/CXX when configuring.
askChoice compiler "Which compiler?" "${XSB_COMPILER:-clang}" \
  "clang|Clang (recommended on up-to-date distros)" \
  "gcc|GCC (recommended on older distros)"

if [ "$compiler" = clang ]; then
  cc=clang; cxx=clang++
else
  cc=gcc; cxx=g++
fi
command -v "$cc" >/dev/null || die "$cc isn't installed. Install it, or pick the other compiler."
command -v "$cxx" >/dev/null || die "$cxx isn't installed. Install it, or pick the other compiler."
cc="$(command -v "$cc")"
cxx="$(command -v "$cxx")"

# 3. Memory allocator. Maps to the STAR_USE_RPMALLOC / STAR_USE_JEMALLOC / STAR_USE_MIMALLOC options in
#    CMakeLists.txt; at most one may be ON.
askChoice allocator "Which memory allocator?" "${XSB_ALLOCATOR:-rpmalloc}" \
  "rpmalloc|Bundled in source/extern, works with any build (recommended)" \
  "jemalloc|Needs a vcpkg build (system jemalloc lacks the je_ prefix xStarbound expects)" \
  "mimalloc|Needs a vcpkg build" \
  "system|Plain glibc malloc"

# 4. Where the libraries come from. System builds use the distro's -dev packages and are dynamically
#    linked. vcpkg builds use the linux-vcpkg-* CMake presets and link the libraries statically, which
#    gives portable binaries (this is how the fork's CI builds its server).
depsDefault="${XSB_DEPS:-system}"
case "$allocator" in jemalloc | mimalloc) depsDefault=vcpkg ;; esac
askChoice deps "Where should the libraries come from?" "$depsDefault" \
  "system|Distro packages, dynamically linked (README: «Dynamically linked builds»)" \
  "vcpkg|vcpkg, statically linked and portable (README: «Statically linked builds»)"

if [ "$deps" = system ]; then
  case "$allocator" in
    jemalloc) die "jemalloc only works with a vcpkg build: Debian's and most distros' jemalloc isn't built with the je_ prefix. Pick vcpkg or another allocator." ;;
    mimalloc) die "mimalloc only works with a vcpkg build. Pick vcpkg or another allocator." ;;
  esac
fi

# Heads-up: CMakeLists.txt never passes -DSTAR_USE_MIMALLOC to the compiler (only jemalloc and rpmalloc
# get their add_definitions), so source/core/StarMemory.cpp falls back to plain malloc even when
# STAR_USE_MIMALLOC=ON. The script still sets the option, but say so.
if [ "$allocator" = mimalloc ]; then
  warn "STAR_USE_MIMALLOC is currently not wired up in CMakeLists.txt (no -DSTAR_USE_MIMALLOC define), so the build will run on plain malloc. rpmalloc is the safe pick."
  askYesNo keepMimalloc "Continue with mimalloc anyway?" n
  [ "$keepMimalloc" = ON ] || die "Cancelled. Re-run and pick another allocator."
fi

if [ "$deps" = vcpkg ]; then
  # The presets read VCPKG_INSTALLATION_ROOT; the README tells people to set VCPKG_ROOT. Accept both.
  vcpkgRoot="${VCPKG_INSTALLATION_ROOT:-${VCPKG_ROOT:-$HOME/.local/opt/vcpkg}}"
  if [ ! -f "$vcpkgRoot/scripts/buildsystems/vcpkg.cmake" ]; then
    die "vcpkg not found at $vcpkgRoot. Install it with:
    git clone https://github.com/microsoft/vcpkg.git ~/.local/opt/vcpkg
    ~/.local/opt/vcpkg/bootstrap-vcpkg.sh -disableMetrics
  or set VCPKG_ROOT to where it lives."
  fi
  [ "$generator" = Ninja ] || die "vcpkg builds use the Ninja presets. Install ninja-build first."
  export VCPKG_INSTALLATION_ROOT="$vcpkgRoot" VCPKG_ROOT="$vcpkgRoot"
  [ "$arch" != i386 ] || warn "i386 vcpkg builds are untested by this script."
fi

# 5. Build type.
askChoice buildType "Which build type?" "${XSB_BUILD_TYPE:-Release}" \
  "Release|Optimised, what you want to play on" \
  "RelWithDebInfo|Optimised, with debug symbols" \
  "Debug|Slow, for debugging"

# 6. Client-only features. These options are forced OFF by CMake when the client isn't built.
steam=OFF; discord=OFF; qtTools=OFF; discordAppId=''
if [ "$target" = full ]; then
  askYesNo steam "Enable Steam integration?" "${XSB_STEAM:-y}"
  askYesNo discord "Enable Discord integration?" "${XSB_DISCORD:-n}"

  # The Discord application ID goes into STAR_DISCORD_APPLICATION_ID, which Rich Presence uses as its client
  # ID. It's a public ID, not a secret. Blank means this fork's app.
  if [ "$discord" = ON ]; then
    defaultDiscordAppId=1581695058623594530
    echo
    while true; do
      readAnswer "${bold}Discord application ID${reset} [default: ${XSB_DISCORD_APP_ID:-$defaultDiscordAppId}]:" \
        "${XSB_DISCORD_APP_ID:-$defaultDiscordAppId}"
      discordAppId="${REPLY//[[:space:]]/}"
      [ -n "$discordAppId" ] || discordAppId="$defaultDiscordAppId"
      # CMake wants a positive integer and the code stores it in a uint64_t (max 18446744073709551615).
      if [[ "$discordAppId" =~ ^[1-9][0-9]{0,19}$ ]] &&
        { [ "${#discordAppId}" -lt 20 ] || [[ "$discordAppId" < 18446744073709551616 ]]; }; then
        break
      fi
      warn "'$discordAppId' isn't a valid Discord application ID (a positive number, like $defaultDiscordAppId)."
      [ "$useDefaults" = no ] || die "Invalid XSB_DISCORD_APP_ID: $discordAppId"
    done
  fi
  askYesNo qtTools "Build the Qt tools (mod_uploader etc., needs Qt 6.7+)?" "${XSB_QT_TOOLS:-n}"
fi

# 7. Static libgcc/libstdc++. CMake only offers this with GCC; the fork's CI turns it on for the static
#    server so the binary runs on older Debian releases.
staticLibstdcxx=OFF
if [ "$compiler" = gcc ] && [ "$deps" = vcpkg ]; then
  defaultStatic=n
  [ "$target" = server ] && defaultStatic=y
  askYesNo staticLibstdcxx "Statically link libgcc and libstdc++ (more portable)?" "${XSB_STATIC_LIBSTDCXX:-$defaultStatic}"
fi

# 8. The Starbound install, a.k.a. `${sbInstall}` in the README. Leave it blank to just build.
sbDefault="${SB_INSTALL:-}"
if [ -z "$sbDefault" ]; then
  for candidate in \
    "$HOME/.steam/steam/steamapps/common/Starbound" \
    "$HOME/.local/share/Steam/steamapps/common/Starbound" \
    "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps/common/Starbound" \
    "$HOME/Steam/steamapps/common/Starbound" \
    "$HOME/steamcmd/starbound"; do
    if [ -f "$candidate/assets/packed.pak" ]; then
      sbDefault="$(realpath "$candidate")"
      break
    fi
  done
fi
[ -n "$sbDefault" ] || sbDefault=none

sbInstall=''
echo
echo "${bold}Where is Starbound installed?${reset} ${dim}(the folder with assets/packed.pak; \"none\" = build only, don't install)${reset}"
while true; do
  readAnswer "Starbound folder [default: $sbDefault]:" "$sbDefault"
  answer="$REPLY"
  if [ "${answer,,}" = none ]; then
    sbInstall=''
    break
  fi
  # Expand a leading ~ by hand, since `read` doesn't.
  case "$answer" in
    "~") answer="$HOME" ;;
    "~/"*) answer="$HOME/${answer#"~/"}" ;;
  esac
  if [ ! -d "$answer" ]; then
    warn "$answer doesn't exist."
    [ "$useDefaults" = no ] || die "Invalid SB_INSTALL: $answer"
    continue
  fi
  answer="$(realpath "$answer")"
  if [ ! -f "$answer/assets/packed.pak" ]; then
    warn "$answer/assets/packed.pak is missing, so this doesn't look like a Starbound install."
    askYesNo useAnyway "Install there anyway?" n
    if [ "$useAnyway" = OFF ]; then
      [ "$useDefaults" = no ] || die "Not installing into $answer without assets/packed.pak."
      continue
    fi
  fi
  sbInstall="$answer"
  break
done

# Use sudo for the install step if the folder isn't writable (e.g. a server under /opt or /srv).
sudo=()
if [ -n "$sbInstall" ] && [ ! -w "$sbInstall" ]; then
  warn "$sbInstall isn't writable by $(id -un)."
  askYesNo useSudo "Use sudo for the install step?" y
  [ "$useSudo" = ON ] || die "Can't install into $sbInstall without write access."
  sudo=(sudo)
fi

# --- Work out the CMake invocation -------------------------------------------------------------------

rpmalloc=OFF; jemalloc=OFF; mimalloc=OFF
case "$allocator" in
  rpmalloc) rpmalloc=ON ;;
  jemalloc) jemalloc=ON ;;
  mimalloc) mimalloc=ON ;;
esac
[ "$target" = full ] && gui=ON || gui=OFF

# Set every option explicitly, so presets and stale caches can't sneak in different values
# (e.g. the linux-vcpkg presets default to jemalloc, Qt tools and tests).
cmakeOptions=(
  -DCMAKE_BUILD_TYPE="$buildType"
  -DSTAR_BUILD_GUI="$gui"
  -DSTAR_BUILD_QT_TOOLS="$qtTools"
  -DSTAR_ENABLE_STEAM_INTEGRATION="$steam"
  -DSTAR_ENABLE_DISCORD_INTEGRATION="$discord"
  -DSTAR_USE_RPMALLOC="$rpmalloc"
  -DSTAR_USE_JEMALLOC="$jemalloc"
  -DSTAR_USE_MIMALLOC="$mimalloc"
  -DSTAR_ENABLE_STATIC_LIBGCC_LIBSTDCXX="$staticLibstdcxx"
  -DBUILD_TESTING=OFF
  -DPACKAGE_XSB_ASSETS=ON
)

# Install.cmake decides between `linux/` and `xsb-linux/` by looking at CMAKE_INSTALL_PREFIX while
# configuring, so the prefix has to be set here and not only at `cmake --install` time.
if [ -n "$sbInstall" ]; then
  cmakeOptions+=(-DCMAKE_INSTALL_PREFIX="$sbInstall")
fi

if [ -n "$discordAppId" ]; then
  cmakeOptions+=(-DSTAR_DISCORD_APPLICATION_ID="$discordAppId")
fi

# Use ccache and mold when they're installed.
if command -v ccache >/dev/null; then
  cmakeOptions+=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
  info "Using ccache."
fi
if command -v mold >/dev/null; then
  cmakeOptions+=(-DCMAKE_LINKER_TYPE=MOLD)
  info "Using mold."
fi

if [ "$deps" = vcpkg ]; then
  buildDir="$srcDir/cmake-build-linux-$arch"
  configure=(cmake --fresh --preset "linux-vcpkg-$arch" "${cmakeOptions[@]}")
  # Server-only: don't let vcpkg pull in SDL & co. through the default "gui" feature.
  [ "$target" = server ] && configure+=(-DVCPKG_MANIFEST_NO_DEFAULT_FEATURES=ON)
else
  buildDir="$srcDir/build"
  configure=(cmake --fresh -S "$srcDir" -B "$buildDir" -G "$generator" "${cmakeOptions[@]}")
fi

# --- Summary -----------------------------------------------------------------------------------------

echo
echo "${bold}Summary${reset}"
printf '  %-14s %s\n' \
  "Build:" "$target" \
  "Compiler:" "$compiler ($cc, $cxx)" \
  "Allocator:" "$allocator" \
  "Libraries:" "$deps" \
  "Build type:" "$buildType" \
  "Build dir:" "$buildDir"
if [ "$target" = full ]; then
  printf '  %-14s %s\n' "Steam:" "$steam" "Discord:" "$discord${discordAppId:+ (app ID $discordAppId)}" "Qt tools:" "$qtTools"
fi
[ "$staticLibstdcxx" = OFF ] || printf '  %-14s %s\n' "Static libstdc++:" "ON"
printf '  %-14s %s\n' "Install to:" "${sbInstall:-(not installing)}"

askYesNo go "Start the build?" y
[ "$go" = ON ] || { info "Cancelled."; exit 0; }

# --- Configure, build, install -----------------------------------------------------------------------

echo
info "Configuring..."
# --fresh drops any old CMake cache, so switching compilers or allocators between runs just works.
run env CC="$cc" CXX="$cxx" "${configure[@]}"

info "Building (this takes a while)..."
run cmake --build "$buildDir" --config "$buildType" --parallel "$(nproc)"

if [ -z "$sbInstall" ]; then
  echo
  info "${green}Build complete!${reset} Binaries are under $buildDir/source/."
  info "Re-run this script with a Starbound folder to install, or see the README for running from the build tree."
  exit 0
fi

info "Installing into $sbInstall..."
run "${sudo[@]}" cmake --install "$buildDir" --config "$buildType"

# Same rule as Install.cmake: binaries go into xsb-linux/ if it already exists, otherwise linux/.
if [ -d "$sbInstall/xsb-linux" ]; then
  binDir="$sbInstall/xsb-linux"
else
  binDir="$sbInstall/linux"
fi

# Copy the launcher scripts next to the binaries (README steps 9 and 11/12).
info "Copying launcher scripts into $binDir..."
run "${sudo[@]}" install -m 755 scripts/linux/xserver.sh "$binDir/xserver.sh"
if [ "$target" = full ]; then
  if [ "$deps" = vcpkg ]; then
    run "${sudo[@]}" install -m 755 scripts/linux/xclient-static.sh "$binDir/xclient.sh"
  else
    run "${sudo[@]}" install -m 755 scripts/linux/xclient.sh "$binDir/xclient.sh"
  fi
  if [ "$qtTools" = ON ]; then
    run "${sudo[@]}" install -m 755 scripts/linux/mod_uploader.sh "$binDir/mod_uploader.sh"
  fi
fi

echo
info "${green}Installed!${reset}"
if [ "$target" = full ]; then
  info "Play with $binDir/xclient.sh, or host with $binDir/xserver.sh."
else
  info "Start the server with $binDir/xserver.sh."
fi

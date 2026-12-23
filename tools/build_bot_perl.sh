#!/usr/bin/env bash
# The Perl of the built-in bot for Linux, macOS and Android (S. 23.12): one program with XSTools of uOK210 linked in
# (static on Linux, so that it runs on any distribution; on macOS it needs only the system's own libraries), plus the
# Perl modules.
# Result: assets/kore/core/linux-<arch>.bin, or macos-arm64.bin AND macos-x86_64.bin (any Mac makes both), picked up
# by CMake.
#
#   tools/build_bot_perl.sh [<perl-5.36.x source folder> <uOK210> <work folder>]
#   tools/build_bot_perl.sh --android <NDK folder> <arm64-v8a | x86_64>     (on Linux; the result is described below)
#
# Without arguments it takes the Perl source from cpan.org and uOK210 from GitHub into build/bot-perl/<arch>.
# On Linux run it on the architecture it is for (compiler, make, python3, curl's headers; on macOS Xcode's command line tools).
# Android runs programs only from the app's library folder: the perl goes to assets/kore/core/jni/<abi>/libbotperl.so,
# its modules to android-<abi>.bin. perl-cross configures it, for a cross build.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
trap 'echo "the bot was not built (line $LINENO); more in: ${WORK:-} *.log" >&2' ERR
MAC=""; if [ "$(uname -s)" = Darwin ]; then MAC=1; fi
JOBS=$(getconf _NPROCESSORS_ONLN)
fetch() {  # <url> <sha256>: downloaded into the current folder and checked
  curl -fsSLo "$(basename "$1")" "$1"
  python3 -c 'import hashlib,sys; sys.exit(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest() != sys.argv[2])' \
    "$(basename "$1")" "$2" || { echo "$1: wrong checksum" >&2; exit 1; }
}
ABI=""
if [ "${1:-}" = --android ] && [ $# = 3 ]; then
  NDK=$(cd "$2" && pwd) ABI=$3; shift 3
  case $ABI in arm64-v8a) TARGET=aarch64-linux-android ;; x86_64) TARGET=x86_64-linux-android ;; *) echo "$ABI?" >&2; exit 2 ;; esac
fi
if [ $# = 0 ]; then
  if [ -n "$MAC" ]; then WORK=macos; else WORK=${ABI:-$(uname -m)}; fi
  WORK="$ROOT/build/bot-perl/$WORK"; mkdir -p "$WORK"; cd "$WORK"
  V=perl-5.36.3
  if [ ! -d "$V" ]; then
    fetch "https://www.cpan.org/src/5.0/$V.tar.gz" f2a1ad88116391a176262dd42dfc52ef22afb40f4c0e9810f15d561e6f1c726a
    tar -xzf "$V.tar.gz"
    if [ -n "$ABI" ]; then
      fetch https://github.com/arsv/perl-cross/releases/download/1.6.5/perl-cross-1.6.5.tar.gz \
        81130cd4b8c6d9eb2a1959f37d44391a46ad6a6794fc41fed5441f74e85e3dd0
      tar -xzf perl-cross-1.6.5.tar.gz -C "$V" --strip-components=1
    fi
  fi
  [ -d uOK210 ] || git clone --depth 1 https://github.com/uaOpenKore/uOK210 uOK210
  set -- "$WORK/$V" "$WORK/uOK210" "$WORK/work"
fi
[ $# = 3 ] || { sed -n '2,10p' "$0"; exit 2; }
mkdir -p "$3"
SRC=$(cd "$1" && pwd) KORE=$(cd "$2" && pwd) WORK=$(cd "$3" && pwd)
PERL="$SRC/perl"
# what gcc lets pass in this old code, clang takes for errors
COLD="-Wno-implicit-function-declaration -Wno-implicit-int -Wno-int-conversion -Wno-incompatible-pointer-types"
COLD="$COLD -Wno-incompatible-function-pointer-types"
CXXOLD="-std=gnu++98 -Wno-c++11-narrowing -Wno-reserved-user-defined-literal"
if [ -n "$ABI" ]; then
  T=$(echo "$NDK"/toolchains/llvm/prebuilt/*/bin)
  GCC="$T/${TARGET}28-clang" GXX="$T/${TARGET}28-clang++" PERL="$SRC/miniperl_top"
  # only the headers of curl out of the system's folder
  mkdir -p "$WORK/inc"; cp -r "$(dirname "$(echo '#include <curl/curl.h>' | cc -E -M - | tr ' ' '\n' | grep -m1 'curl/curl\.h$')")" "$WORK/inc/"
  CURL_CFLAGS="-I$WORK/inc"
elif [ -n "$MAC" ]; then
  export MACOSX_DEPLOYMENT_TARGET=13.3  # as the client's
  # Every object for both processors at once: Perl's own way to a universal program (README.macosx). Only the
  # preprocessor's output cannot be for two, hence the wrappers.
  for c in clang clang++; do
    cat > "$WORK/$c" <<SH
#!/bin/sh
for a in "\$@"; do case \$a in -E|-S|-M|-MM) exec /usr/bin/$c "\$@" ;; esac; done
exec /usr/bin/$c -arch arm64 -arch x86_64 "\$@"
SH
    chmod +x "$WORK/$c"
  done
  GCC="$WORK/clang" GXX="$WORK/clang++"
  # Configure looks at the processor it runs on; of all it finds only the size of long double differs, and the bot
  # does not need that type
  CONF=(-Dcc="$GCC" -Ud_longdbl)
else
  GCC=gcc GXX=g++ CONF=(-Dcc=gcc -Accflags=-fPIC -Aldflags=-static)
  COLD="" CXXOLD="-std=gnu++98 -fpermissive"
fi
cd "$SRC"
if [ ! -x perl ] || [ ! -f perlmain.c ]; then
 if [ -n "$ABI" ]; then
  # futimes: the headers for Android 9 do not have it, the library does
  ./configure --target=$TARGET --prefix=/opt/bornrok-perl --all-static --with-cc="$GCC" --with-ranlib="$T/llvm-ranlib" \
    --with-ar="$T/llvm-ar" --with-nm="$T/llvm-nm" --with-readelf="$T/llvm-readelf" --with-objdump="$T/llvm-objdump" \
    -Accflags=-fPIC -Aldflags=-static -Ud_futimes -Dsysroot="$(dirname "$T")/sysroot" \
    -Dnoextensions='DB_File GDBM_File NDBM_File ODBM_File' > "$WORK/configure.log" 2>&1
  make -j"$JOBS" > "$WORK/make.log" 2>&1
  # perl-cross builds the code of these modules, but leaves their .pm where they are
  for d in $(sed -n "s/^fullpath_static_ext='\(.*\)'/\1/p" config.sh); do
    rm -f "$d/pm_to_blib"
    for try in 1 2; do  # the first one may only write the Makefile anew
      make -C "$d" PERL_CORE=1 LIBPERL=libperl.a pm_to_blib >> "$WORK/make.log" 2>&1 && break
    done
    [ -f "$d/pm_to_blib" ]
  done
 else
  ./Configure -des -Uusedl "${CONF[@]}" -Dprefix=/opt/bornrok-perl \
    -Dman1dir=none -Dman3dir=none -Dnoextensions='DB_File GDBM_File NDBM_File ODBM_File' > "$WORK/configure.log" 2>&1
  make -j"$JOBS" > "$WORK/make.log" 2>&1
 fi
fi
P="$PERL -I$SRC/lib"

# XSTools
rm -rf "$WORK/xs"; cp -r "$KORE/src/auto/XSTools" "$WORK/xs"; cd "$WORK/xs"
# no terminal interface, and no downloads of its own: the bot has neither
sed '/consoleui/d;/INCLUDE/d' unix/unix.xs > unix.xs.new && mv unix.xs.new unix/unix.xs
CC="$($P -MConfig -e 'print $Config{ccflags}') -O2 -w -I$SRC -I. -include $PWD/version.h"
printf '#define XS_VERSION "1.0"\n#define VERSION "1.0"\n' > version.h
xs() { $P "$SRC/lib/ExtUtils/xsubpp" $3 -typemap "$SRC/lib/ExtUtils/typemap" "$1" > "$2"; }
xs PathFinding/PathFinding.xs PathFinding/PathFinding.xs.cpp -C++
xs Translation/Translation.xs Translation/Translation.xs.cpp -C++
xs unix/unix.xs unix/unix.cpp -C++
xs utils/perl/Benchmark.xs utils/perl/Benchmark.cpp -C++
xs utils/perl/HttpReader.xs utils/perl/HttpReader.cpp -C++
xs utils/perl/Whirlpool.xs utils/perl/Whirlpool.c ""
xs utils/perl/Rijndael.xs utils/perl/Rijndael.xs.cpp -C++
xs PaddedPackets/PaddedPackets.xs PaddedPackets/PaddedPackets.xs.cpp -C++
xs misc/misc.xs misc/misc.c ""
xs misc/fastutils.xs misc/fastutils.cpp -C++
cat > nocurl.c <<'C'
typedef void CURL;
CURL *curl_easy_init(void) { return 0; }
int curl_easy_setopt(CURL *c, int o, ...) { return 1; }
int curl_easy_perform(CURL *c) { return 1; }
int curl_easy_getinfo(CURL *c, int o, ...) { return 1; }
const char *curl_easy_strerror(int e) { return "no network access"; }
void curl_easy_cleanup(CURL *c) {}
int curl_global_init(long f) { return 0; }
void *curl_slist_append(void *l, const char *s) { return 0; }
void curl_slist_free_all(void *l) {}
C
OBJ="" ALL="" RULES=""
for f in PathFinding/algorithm.cpp PathFinding/PathFinding.xs.cpp Translation/{filereader,translator,utils,unixfilereader}.cpp \
  Translation/Translation.xs.cpp unix/unix.cpp utils/{http-reader,std-http-reader,mirror-http-reader,Rijndael}.cpp \
  utils/c-bindings/http-reader.cpp utils/perl/{HttpReader,Rijndael.xs,Benchmark}.cpp utils/perl/Whirlpool.c \
  utils/{whirlpool-algorithm,rijndael-alg-fst,rijndael-api-fst,aes-cfb}.c \
  PaddedPackets/Algorithms/{cast,feal8,mcg_cipher,misty1,rmd128,safer,seal,snefru,tiger,turtle}.c \
  PaddedPackets/Algorithms/algorithms.cpp PaddedPackets/{block,engine,PaddedPackets.xs}.cpp misc/misc.c misc/fastutils.cpp nocurl.c \
  $(find OSL -name '*.cpp' -not -path '*/test/*' -not -path '*/doc/*' -not -ipath '*/win32/*' -not -path '*/Unix/*' | sort); do
  o="$WORK/xs/$(echo "$f" | tr / _).o"; OBJ="$OBJ $o"
  case $f in *.c) c="$GCC $CC $COLD" ;; *) c="$GXX $CC $CXXOLD" ;; esac
  n=$(basename "$o"); ALL="$ALL $n"
  RULES="$RULES$n: $f"$'\n\t@'"$c ${CURL_CFLAGS:-} -c $f -o $n"$'\n'
done
printf 'all:%s\n%s' "$ALL" "$RULES" > jobs.mk
make -f jobs.mk -j"$JOBS" all

# perl once more, with XSTools as one of its own extensions
cd "$SRC"
python3 - perlmain.c "$WORK/main.c" <<'PY'
import sys
s = open(sys.argv[1]).read()
decl = boot = ''
for m in ('XSTools FastUtils Utils::Rijndael Utils::Whirlpool Network::PaddedPackets PathFinding Utils::HttpReader '
          'Utils::Benchmark Translation Utils::Unix').split():
    c = 'boot_' + m.replace('::', '__')
    decl += f'EXTERN_C void {c} (pTHX_ CV* cv);\n'
    boot += f'    newXS("{m}::bootstrap", {c}, file);\n'
a, b = 'EXTERN_C void boot_attributes', '    newXS("attributes::bootstrap"'
assert s.count(a) == 1 and s.count(b) == 1
open(sys.argv[2], 'w').write(s.replace(a, decl + a).replace(b, boot + b))
PY
$GCC $($P -MConfig -e 'print $Config{ccflags}') -O2 -w -DPERL_CORE -I. -c "$WORK/main.c" -o "$WORK/main.o"
LIBS=$(find lib/auto -name '*.a' | sort)
OUT="$WORK/out"; rm -rf "$OUT"; mkdir -p "$OUT/lib"
if [ -n "$ABI" ]; then  # pages of 16 KB: Android 15
  # Bionic on ARM64 ends a static program whose thread-local segment is aligned to less than 64
  echo '__attribute__((aligned(64), used, retain)) __thread char bornrok_tls[64];' > "$WORK/tls.c"
  $GCC -fno-emulated-tls -c "$WORK/tls.c" -o "$WORK/tls.o"
  $GXX -static -Wl,-z,max-page-size=16384 -o "$OUT/perl" "$WORK/main.o" "$WORK/tls.o" $OBJ $LIBS $(cat ext.libs 2>/dev/null) \
    libperl.a -lm -ldl
  "$T/llvm-strip" "$OUT/perl"
  NAME="android-$ABI.bin"
elif [ -n "$MAC" ]; then
  $GXX -o "$OUT/perl" "$WORK/main.o" $OBJ $LIBS $(cat ext.libs 2>/dev/null) libperl.a -lm
  strip -x "$OUT/perl"
  codesign -f -s - "$OUT/perl"  # Apple Silicon runs nothing unsigned, and strip has broken the linker's signature
else
  $GXX -static -o "$OUT/perl" "$WORK/main.o" $OBJ $LIBS $(cat ext.libs 2>/dev/null) libperl.a -lm -lcrypt -lpthread
  strip "$OUT/perl"
  NAME="linux-$(uname -m).bin"
fi

# the modules: everything a plugin may ask for, without documentation and the tools that build Perl
if [ -n "$ABI" ]; then
  rm -rf "$WORK/inst"; make install.perl DESTDIR="$WORK/inst" > "$WORK/install.log" 2>&1
  L=$(dirname "$(find "$WORK/inst" -path '*/ExtUtils' -prune -o -name strict.pm -print)")
  A=$(dirname "$(find "$L"/*-linux -maxdepth 1 -name Config.pm)")
  cp -r "$L/." "$OUT/lib"; rm -rf "$OUT/lib/$(basename "$A")"; cp -r "$A/." "$OUT/lib"
else
  cp -r lib/. "$OUT/lib"
fi
chmod -R u+w "$OUT/lib"  # Perl's build leaves its modules read-only, which stops everyone but root
cd "$OUT/lib"
rm -rf CPAN* App TAP Test Test2 Pod pod ExtUtils Module Perl unicore/Name* perl5db.pl Unicode/Collate Locale/Maketext* Archive autodie*
find . -type f ! -name '*.pm' ! -name '*.pl' ! -name '*.al' ! -name '*.ix' ! -name '*.ld' -delete
find . -name '*.t' -delete; find . -type d -empty -delete
$P -e 'for my $f (@ARGV) { open my $h,"<:raw",$f or die; local $/; my $s=<$h>; close $h;
  next if $s =~ /^__DATA__/m; $s =~ s/^__END__\r?\n.*//ms; $s =~ s/^=(?:pod|head\d|over|item|begin|for|encoding|back)\b.*?^=cut\b[^\n]*\n//msg;
  open $h,">:raw",$f or die; print $h $s }' $(find . -name '*.pm')
# does it run, with XSTools in it?
if [ -n "$ABI" ] && ! "$OUT/perl" -e 1 2>/dev/null; then echo "$ABI: not run here"; else
env -i LC_ALL=C PERL5LIB="$OUT/lib" "$OUT/perl" -e 'use strict; use IO::Socket::INET; use Time::HiRes qw(time); use Encode;
  use Storable; use Compress::Zlib; use List::Util; Time::HiRes::sleep(0.05); time() =~ /^\d+\.\d/ or die "no fine clock"; XSTools::bootstrap("XSTools"); PathFinding::bootstrap("PathFinding");
  print "perl $^V on $^O: works\n"'
fi
if [ -n "$ABI" ]; then
  mkdir -p "$ROOT/assets/kore/core/jni/$ABI"; mv "$OUT/perl" "$ROOT/assets/kore/core/jni/$ABI/libbotperl.so"
fi
cd "$ROOT"
if [ -n "$MAC" ]; then
  mv "$OUT/perl" "$WORK/perl.both"
  for a in arm64 x86_64; do
    lipo "$WORK/perl.both" -thin $a -output "$OUT/perl"
    codesign -f -s - "$OUT/perl"
    python3 tools/pack_bot_core.py --dir "$OUT" "macos-$a.bin"
  done
  exit
fi
python3 tools/pack_bot_core.py --dir "$OUT" "$NAME"

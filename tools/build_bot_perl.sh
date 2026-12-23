#!/usr/bin/env bash
# The Perl of the built-in bot for Linux and macOS (S. 23.12): one program with XSTools of uOK210 linked in (static on
# Linux, so that it runs on any distribution; on macOS it needs only the system's own libraries), plus the Perl modules.
# Result: assets/kore/core/linux-<arch>.bin or macos-<arch>.bin, picked up by CMake.
#
#   tools/build_bot_perl.sh [<perl-5.36.x source folder> <uOK210> <work folder>]
#
# Without arguments it takes the Perl source from cpan.org and uOK210 from GitHub into build/bot-perl/<arch>.
# Run it on the architecture it is for (compiler, make, python3, curl's headers; on macOS Xcode's command line tools).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
MAC=""; if [ "$(uname -s)" = Darwin ]; then MAC=1; fi
JOBS=$(getconf _NPROCESSORS_ONLN)
if [ $# = 0 ]; then
  WORK="$ROOT/build/bot-perl/$(uname -m)"; mkdir -p "$WORK"; cd "$WORK"
  V=perl-5.36.3 SUM=f2a1ad88116391a176262dd42dfc52ef22afb40f4c0e9810f15d561e6f1c726a
  if [ ! -d "$V" ]; then
    curl -fsSLo "$V.tar.gz" "https://www.cpan.org/src/5.0/$V.tar.gz"
    python3 -c 'import hashlib,sys; sys.exit(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest() != sys.argv[2])' \
      "$V.tar.gz" "$SUM" || { echo "$V.tar.gz: wrong checksum" >&2; exit 1; }
    tar -xzf "$V.tar.gz"
  fi
  [ -d uOK210 ] || git clone --depth 1 https://github.com/uaOpenKore/uOK210 uOK210
  set -- "$WORK/$V" "$WORK/uOK210" "$WORK/work"
fi
[ $# = 3 ] || { sed -n '2,10p' "$0"; exit 2; }
mkdir -p "$3"
SRC=$(cd "$1" && pwd) KORE=$(cd "$2" && pwd) WORK=$(cd "$3" && pwd)
if [ -n "$MAC" ]; then
  export MACOSX_DEPLOYMENT_TARGET=13.3  # as the client's
  GCC=clang GXX=clang++ CONF=(-Dcc=clang)
  # what gcc lets pass in this old code, clang takes for errors
  COLD="-Wno-implicit-function-declaration -Wno-implicit-int -Wno-int-conversion -Wno-incompatible-pointer-types"
  COLD="$COLD -Wno-incompatible-function-pointer-types"
  CXXOLD="-std=gnu++98 -Wno-c++11-narrowing -Wno-reserved-user-defined-literal"
else
  GCC=gcc GXX=g++ CONF=(-Dcc=gcc -Accflags=-fPIC -Aldflags=-static)
  COLD="" CXXOLD="-std=gnu++98 -fpermissive"
fi
cd "$SRC"
if [ ! -x perl ] || [ ! -f perlmain.c ]; then
  ./Configure -des -Uusedl "${CONF[@]}" -Dprefix=/opt/bornrok-perl \
    -Dman1dir=none -Dman3dir=none -Dnoextensions='DB_File GDBM_File NDBM_File ODBM_File' > "$WORK/configure.log" 2>&1
  make -j"$JOBS" > "$WORK/make.log" 2>&1
fi
P="$SRC/perl -I$SRC/lib"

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
if [ -n "$MAC" ]; then
  $GXX -o "$OUT/perl" "$WORK/main.o" $OBJ $LIBS $(cat ext.libs 2>/dev/null) libperl.a -lm
  strip -x "$OUT/perl"
  codesign -f -s - "$OUT/perl"  # Apple Silicon runs nothing unsigned, and strip has broken the linker's signature
  NAME="macos-$(uname -m).bin"
else
  $GXX -static -o "$OUT/perl" "$WORK/main.o" $OBJ $LIBS $(cat ext.libs 2>/dev/null) libperl.a -lm -lcrypt -lpthread
  strip "$OUT/perl"
  NAME="linux-$(uname -m).bin"
fi

# the modules: everything a plugin may ask for, without documentation and the tools that build Perl
cp -r lib/. "$OUT/lib"
cd "$OUT/lib"
rm -rf CPAN* App TAP Test Test2 Pod pod ExtUtils Module Perl unicore/Name* perl5db.pl Unicode/Collate Locale/Maketext* Archive autodie*
find . -type f ! -name '*.pm' ! -name '*.pl' ! -name '*.al' ! -name '*.ix' ! -name '*.ld' -delete
find . -name '*.t' -delete; find . -type d -empty -delete
"$SRC/perl" -I"$SRC/lib" -e 'for my $f (@ARGV) { open my $h,"<:raw",$f or die; local $/; my $s=<$h>; close $h;
  next if $s =~ /^__DATA__/m; $s =~ s/^__END__\r?\n.*//ms; $s =~ s/^=(?:pod|head\d|over|item|begin|for|encoding|back)\b.*?^=cut\b[^\n]*\n//msg;
  open $h,">:raw",$f or die; print $h $s }' $(find . -name '*.pm')
# does it run, with XSTools in it?
env -i LC_ALL=C PERL5LIB="$OUT/lib" "$OUT/perl" -e 'use strict; use IO::Socket::INET; use Time::HiRes; use Encode;
  use Storable; use Compress::Zlib; use List::Util; XSTools::bootstrap("XSTools"); PathFinding::bootstrap("PathFinding");
  print "perl $^V on $^O: works\n"'
cd "$ROOT"
python3 tools/pack_bot_core.py --dir "$OUT" "$NAME"

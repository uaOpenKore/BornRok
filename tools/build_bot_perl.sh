#!/usr/bin/env bash
# The Perl of the built-in bot for Linux (S. 23.12): one static program with XSTools of uOK210 linked in, so that it
# runs on any distribution, plus the Perl modules. Result: assets/kore/core/linux-<arch>.bin, picked up by CMake.
#
#   tools/build_bot_perl.sh <perl-5.36.x source folder> <uOK210> <work folder>
#
# The source: https://www.cpan.org/src/5.0/ . Run it on the architecture it is for (gcc, make, python3; curl's headers).
set -euo pipefail
SRC=$(realpath "$1") KORE=$(realpath "$2") WORK=$3 ROOT=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$WORK"; WORK=$(realpath "$WORK")
cd "$SRC"
if [ ! -x perl ] || [ ! -f perlmain.c ]; then
  ./Configure -des -Uusedl -Dcc=gcc -Accflags=-fPIC -Aldflags=-static -Dprefix=/opt/bornrok-perl \
    -Dman1dir=none -Dman3dir=none -Dnoextensions='DB_File GDBM_File NDBM_File ODBM_File' > "$WORK/configure.log" 2>&1
  make -j"$(nproc)" > "$WORK/make.log" 2>&1
fi
P="$SRC/perl -I$SRC/lib"

# XSTools
rm -rf "$WORK/xs"; cp -r "$KORE/src/auto/XSTools" "$WORK/xs"; cd "$WORK/xs"
# no terminal interface, and no downloads of its own: the bot has neither
sed -i '/consoleui/d;/INCLUDE/d' unix/unix.xs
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
OBJ=""
for f in PathFinding/algorithm.cpp PathFinding/PathFinding.xs.cpp Translation/{filereader,translator,utils,unixfilereader}.cpp \
  Translation/Translation.xs.cpp unix/unix.cpp utils/{http-reader,std-http-reader,mirror-http-reader,Rijndael}.cpp \
  utils/c-bindings/http-reader.cpp utils/perl/{HttpReader,Rijndael.xs,Benchmark}.cpp utils/perl/Whirlpool.c \
  utils/{whirlpool-algorithm,rijndael-alg-fst,rijndael-api-fst,aes-cfb}.c \
  PaddedPackets/Algorithms/{cast,feal8,mcg_cipher,misty1,rmd128,safer,seal,snefru,tiger,turtle}.c \
  PaddedPackets/Algorithms/algorithms.cpp PaddedPackets/{block,engine,PaddedPackets.xs}.cpp misc/misc.c misc/fastutils.cpp nocurl.c \
  $(find OSL -name '*.cpp' -not -path '*/test/*' -not -path '*/doc/*' -not -ipath '*/win32/*' -not -path '*/Unix/*' | sort); do
  o="$WORK/xs/$(echo "$f" | tr / _).o"; OBJ="$OBJ $o"
  case $f in *.c) echo "gcc $CC ${CURL_CFLAGS:-} -c $f -o $o" ;; *) echo "g++ -std=gnu++98 -fpermissive $CC ${CURL_CFLAGS:-} -c $f -o $o" ;; esac
done > jobs
xargs -P "$(nproc)" -I{} sh -c '{} || { echo "failed: {}" >&2; exit 255; }' < jobs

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
gcc $($P -MConfig -e 'print $Config{ccflags}') -O2 -w -DPERL_CORE -I. -c "$WORK/main.c" -o "$WORK/main.o"
LIBS=$(find lib/auto -name '*.a' | sort)
OUT="$WORK/out"; rm -rf "$OUT"; mkdir -p "$OUT/lib"
g++ -static -o "$OUT/perl" "$WORK/main.o" $OBJ $LIBS $(cat ext.libs 2>/dev/null) libperl.a -lm -lcrypt -lpthread
strip "$OUT/perl"

# the modules: everything a plugin may ask for, without documentation and the tools that build Perl
cp -r lib/. "$OUT/lib"
cd "$OUT/lib"
rm -rf CPAN* App TAP Test Test2 Pod pod ExtUtils Module Perl unicore/Name* perl5db.pl Unicode/Collate Locale/Maketext* Archive autodie*
find . -type f ! -name '*.pm' ! -name '*.pl' ! -name '*.al' ! -name '*.ix' ! -name '*.ld' -delete
find . -name '*.t' -delete; find . -type d -empty -delete
"$SRC/perl" -I"$SRC/lib" -e 'for my $f (@ARGV) { open my $h,"<:raw",$f or die; local $/; my $s=<$h>; close $h;
  next if $s =~ /^__DATA__/m; $s =~ s/^__END__\r?\n.*//ms; $s =~ s/^=(?:pod|head\d|over|item|begin|for|encoding|back)\b.*?^=cut\b[^\n]*\n//msg;
  open $h,">:raw",$f or die; print $h $s }' $(find . -name '*.pm')
cd "$ROOT"
python3 tools/pack_bot_core.py --dir "$OUT" "linux-$(uname -m).bin"

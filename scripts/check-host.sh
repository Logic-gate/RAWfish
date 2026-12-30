#!/bin/sh
# PC-only sanity check: compiles both halves with the host gcc.
# The Android side is only syntax/type-checked against NDK headers fetched
# from AOSP (LineageOS mirror) at PINNED commits and checked against
# scripts/ndk-headers.sha256 (they were fetched from a moving branch until
# 0.1.2: October 2026 audit); the real build is build-android.sh.
set -eu
# Runs a host test and prints its last line; a failing test fails the
# check. (Until 0.1.3 the tests ran as "test | tail -1": in sh a pipeline's
# status is its last command's, so a FAILED test printed FAILED and the
# check still passed -- found while adding the CI.)
run_test() {
    out=$("$@" 2>&1) || { printf '%s\n' "$out"; echo "FAILED: $*" >&2; exit 1; }
    printf '%s\n' "$out" | tail -1
}
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
hdr=${NDK_HEADERS:-/tmp/ndkhdr}
av_rev=43a832b45a7129f3db1357c18157dcfcfa53b82e      # LineageOS android_frameworks_av, lineage-21.0, Oct 2026
native_rev=bb156c091b21aab6e5752bc7368832065c2fa0c8  # LineageOS android_frameworks_native, idem
if [ ! -f "$hdr/.pinned-$av_rev" ]; then
    rm -rf "$hdr"
    mkdir -p "$hdr/camera" "$hdr/media" "$hdr/android"
    av=https://raw.githubusercontent.com/LineageOS/android_frameworks_av/$av_rev
    for f in NdkCameraManager NdkCameraDevice NdkCameraError NdkCameraMetadata \
             NdkCameraMetadataTags NdkCameraWindowType NdkCaptureRequest NdkCameraCaptureSession; do
        curl -sfL "$av/camera/ndk/include/camera/$f.h" -o "$hdr/camera/$f.h"
    done
    for f in NdkImage NdkImageReader NdkMediaError; do
        curl -sfL "$av/media/ndk/include/media/$f.h" -o "$hdr/media/$f.h"
    done
    curl -sfL https://raw.githubusercontent.com/LineageOS/android_frameworks_native/$native_rev/libs/nativewindow/include/android/native_window.h \
        -o "$hdr/android/native_window.h"
    ( cd "$hdr" && sha256sum -c --quiet "$root/scripts/ndk-headers.sha256" ) || { echo "NDK headers: checksum mismatch (scripts/ndk-headers.sha256)" >&2; exit 1; }
    touch "$hdr/.pinned-$av_rev"
    # bionic's system properties (Exif Make/Model): a stand-in for the host.
    mkdir -p "$hdr/sys"
    printf '#pragma once\n#define PROP_VALUE_MAX 92\nint __system_property_get(const char *name, char *value);\n' > "$hdr/sys/system_properties.h"
    # Tiny stand-ins for headers we never use.
    echo '#pragma once
typedef struct _JNIEnv JNIEnv; typedef void *jobject;' > "$hdr/jni.h"
    echo '#pragma once
#include <stdint.h>' > "$hdr/android/data_space.h"
    echo '#pragma once
typedef struct AHardwareBuffer AHardwareBuffer;
enum { AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM = 1, AHARDWAREBUFFER_FORMAT_R8G8B8X8_UNORM = 2, AHARDWAREBUFFER_FORMAT_R5G6B5_UNORM = 4 };' > "$hdr/android/hardware_buffer.h"
    echo '#pragma once
#include <stdint.h>
typedef struct ARect { int32_t left, top, right, bottom; } ARect;' > "$hdr/android/rect.h"
    echo '#pragma once
#include <stddef.h>
#define __INTRODUCED_IN(x)
#define __ANDROID_API__ 34' > "$hdr/stub_prefix.h"
fi
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -fsyntax-only \
    -include "$hdr/stub_prefix.h" -I "$hdr" -I "$root/android" "$root/android/rawfish-ir.c"
echo "android/rawfish-ir.c: OK (syntax/types)"
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -fsyntax-only "$root/android/dngwrite.c" -I "$root/android"
echo "android/dngwrite.c: OK"
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -fsyntax-only "$root/android/exifwrite.c" -I "$root/android"
echo "android/exifwrite.c: OK"
# A second pass at -O2: the optimiser's flow analysis finds bugs -fsyntax-only
# misses (e.g. use of an uninitialised variable). Compile to an object we throw
# away; this only checks, it does not build the shipped binary (the NDK does).
gcc -std=c11 -D_GNU_SOURCE -O2 -Wall -Wextra -Werror -c \
    -include "$hdr/stub_prefix.h" -I "$hdr" -I "$root/android" "$root/android/rawfish-ir.c" -o /dev/null
echo "android/rawfish-ir.c: OK (-O2 flow analysis)"
gcc -std=c11 -D_GNU_SOURCE -O2 -Wall -Wextra -Werror -c "$root/android/dngwrite.c" -I "$root/android" -o /dev/null
echo "android/dngwrite.c: OK (-O2)"
# The NDK compiles with clang, which has warnings gcc lacks: check with it too if present.
if command -v clang >/dev/null 2>&1; then
    clang -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -fsyntax-only \
        -include "$hdr/stub_prefix.h" -I "$hdr" -I "$root/android" "$root/android/rawfish-ir.c"
    echo "android/rawfish-ir.c: OK with clang"
else
    echo "android/rawfish-ir.c: clang not installed, NDK-only warnings not checked"
fi
# Same flags as sailfish/Makefile (no -D_GNU_SOURCE: the file must declare
# what it needs itself, as on the build engine), warnings as errors.
gcc -std=c11 -Wall -Wextra -Werror -o /tmp/indraw-host "$root/sailfish/rawfish-ir.c" "$root/sailfish/controller.c" "$root/sailfish/ctl_exposure.c" "$root/sailfish/ctl_focus.c" "$root/sailfish/ctl_view.c" "$root/sailfish/ctl_shoot.c" "$root/sailfish/yuvjpeg.c" "$root/sailfish/yuvproc.c" "$root/sailfish/lensfix.c" "$root/sailfish/looks.c" "$root/sailfish/super8.c" "$root/sailfish/leaks.c" "$root/sailfish/tones.c" "$root/sailfish/grain.c" "$root/sailfish/colourfix.c" "$root/sailfish/adjust.c" "$root/sailfish/rolapoid.c" "$root/sailfish/rolapoid_photo.c" "$root/android/exifwrite.c" -ldl -lpthread -lm -ljpeg
echo "sailfish/rawfish-ir.c + controller: OK"
# The device-profile readers (override-hal.json over the shipped profile):
# integer keys, the focus calibration, vendor_request and session_request.
gcc -std=c11 -Wall -Wextra -Werror -o /tmp/indraw-profile-test "$root/sailfish/tests/profile_test.c" "$root/sailfish/controller.c" "$root/sailfish/ctl_exposure.c" "$root/sailfish/ctl_focus.c" "$root/sailfish/ctl_view.c" "$root/sailfish/ctl_shoot.c" "$root/sailfish/yuvjpeg.c" "$root/sailfish/yuvproc.c" "$root/sailfish/lensfix.c" "$root/sailfish/looks.c" "$root/sailfish/super8.c" "$root/sailfish/leaks.c" "$root/sailfish/tones.c" "$root/sailfish/grain.c" "$root/sailfish/colourfix.c" "$root/sailfish/adjust.c" "$root/sailfish/rolapoid.c" "$root/sailfish/rolapoid_photo.c" "$root/android/exifwrite.c" -ldl -lpthread -lm -ljpeg
run_test /tmp/indraw-profile-test
gcc -std=c11 -O2 -Wall -Wextra -Werror -c "$root/sailfish/rawfish-ir.c" -o /dev/null
gcc -std=c11 -O2 -Wall -Wextra -Werror -c "$root/sailfish/controller.c" -o /dev/null
# The controller runs without Android or Qt: its host test (sailfish/tests).
gcc -std=c11 -Wall -Wextra -Werror -o /tmp/indraw-ctl-test "$root/sailfish/tests/controller_test.c" "$root/sailfish/controller.c" "$root/sailfish/ctl_exposure.c" "$root/sailfish/ctl_focus.c" "$root/sailfish/ctl_view.c" "$root/sailfish/ctl_shoot.c" -lpthread -lm
/tmp/indraw-ctl-test
# The controller during a capture: the focus and view commands decided
# meanwhile are held and sent after it, in order (they were lost until 0.3.8).
gcc -std=c11 -Wall -Wextra -Werror -o /tmp/indraw-ctl-busy-test "$root/sailfish/tests/controller_busy_test.c" "$root/sailfish/controller.c" "$root/sailfish/ctl_exposure.c" "$root/sailfish/ctl_focus.c" "$root/sailfish/ctl_view.c" "$root/sailfish/ctl_shoot.c" -lpthread -lm
run_test /tmp/indraw-ctl-busy-test
# The controller under two threads (the event reader and the CLI's commands),
# with ThreadSanitizer, and with Helgrind when valgrind is installed: the one
# part of the code these tools can run (the engine needs the Camera2 HAL).
gcc -std=c11 -g -O1 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -fsanitize=thread -o /tmp/indraw-ctl-tsan \
    "$root/sailfish/tests/controller_stress_test.c" "$root/sailfish/controller.c" "$root/sailfish/ctl_exposure.c" \
    "$root/sailfish/ctl_focus.c" "$root/sailfish/ctl_view.c" "$root/sailfish/ctl_shoot.c" -lpthread -lm
# (no pipe: in sh, a pipeline's status is its last command's, and a TSan
# report must fail the check)
out=$(TSAN_OPTIONS="halt_on_error=1" /tmp/indraw-ctl-tsan 2>&1) || { echo "$out"; echo "tsan: FAILED" >&2; exit 1; }
echo "tsan: $out"
if command -v valgrind >/dev/null 2>&1; then
    gcc -std=c11 -g -O1 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -o /tmp/indraw-ctl-hg \
        "$root/sailfish/tests/controller_stress_test.c" "$root/sailfish/controller.c" "$root/sailfish/ctl_exposure.c" \
        "$root/sailfish/ctl_focus.c" "$root/sailfish/ctl_view.c" "$root/sailfish/ctl_shoot.c" -lpthread -lm
    out=$(valgrind --tool=helgrind --error-exitcode=3 -q /tmp/indraw-ctl-hg 2>&1) || { echo "$out"; echo "helgrind: FAILED" >&2; exit 1; }
    echo "helgrind: $out"
else
    echo "helgrind: skipped (valgrind not installed)"
fi
gcc -std=c11 -O2 -Wall -Wextra -Werror -c "$root/sailfish/ctl_exposure.c" -o /dev/null
gcc -std=c11 -Wall -Wextra -Werror -o /tmp/indraw-exp-test "$root/sailfish/tests/exposure_test.c" "$root/sailfish/ctl_exposure.c" -lm
run_test /tmp/indraw-exp-test
gcc -std=c11 -O2 -Wall -Wextra -Werror -c "$root/sailfish/ctl_focus.c" -o /dev/null
gcc -std=c11 -Wall -Wextra -Werror -o /tmp/indraw-foc-test "$root/sailfish/tests/focus_test.c" "$root/sailfish/ctl_focus.c" -lm
run_test /tmp/indraw-foc-test
gcc -std=c11 -O2 -Wall -Wextra -Werror -c "$root/sailfish/ctl_view.c" -o /dev/null
gcc -std=c11 -Wall -Wextra -Werror -o /tmp/indraw-view-test "$root/sailfish/tests/view_test.c" "$root/sailfish/ctl_view.c" -lm
run_test /tmp/indraw-view-test
gcc -std=c11 -O2 -Wall -Wextra -Werror -c "$root/sailfish/ctl_shoot.c" -o /dev/null
gcc -std=c11 -Wall -Wextra -Werror -o /tmp/indraw-shoot-test "$root/sailfish/tests/shoot_test.c" "$root/sailfish/ctl_shoot.c" -lm
run_test /tmp/indraw-shoot-test
gcc -std=c11 -Wall -Wextra -Werror -o /tmp/indraw-yuvsize-test "$root/sailfish/tests/yuvsize_test.c" -lm
run_test /tmp/indraw-yuvsize-test
echo "sailfish/rawfish-ir.c: OK (-O2)"

# RPM specs: in %install every line is a shell command, so a line that is
# The app is built from app/ alone (sfdk), so it carries its own copy of the
# licence for its %license: the two must stay the same file.
cmp -s "$root/LICENSE" "$root/app/LICENSE" || { echo "app/LICENSE differs from LICENSE: copy it again" >&2; exit 1; }
echo "licence: app/LICENSE = LICENSE (OK)"
# Our noise reduction on YUV frames: alignment, merge, colour filter, on
# synthetic frames, under ASan/UBSan.
gcc -std=c11 -O2 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -fsanitize=address,undefined \
    -I "$root/sailfish" -o /tmp/indraw-yuvproc-test "$root/sailfish/tests/yuvproc_test.c" "$root/sailfish/yuvproc.c" -lpthread -lm
run_test /tmp/indraw-yuvproc-test
# Our JPEG writer: noisy images, so that libjpeg grows its output buffer (a
# writer that returned the first buffer crashed every photo of 0.3.0 and no
# test saw it: the file was only compiled). Decoded back; under ASan/UBSan.
gcc -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -I "$root/sailfish" -o /tmp/indraw-yuvjpeg-test "$root/sailfish/tests/yuvjpeg_test.c" "$root/sailfish/yuvjpeg.c" -ljpeg
run_test /tmp/indraw-yuvjpeg-test
# Translations: every text shown on screen (qsTr / tr) is in the .ts files,
# and every language file has a translation for each (lupdate into a
# scratch copy, compared with the committed files). Skipped without lupdate.
lupd=$(command -v lupdate || ls /usr/lib/qt5/bin/lupdate 2>/dev/null || true)
if [ -n "$lupd" ]; then
    tdir=$(mktemp -d)
    cp "$root"/app/translations/*.ts "$tdir"/
    ( cd "$root/app" && "$lupd" -no-obsolete -locations none qml/*.qml rawfish-ir-preview.cpp main.cpp -ts "$tdir"/rawfish-ir.ts "$tdir"/rawfish-ir-*.ts >/dev/null 2>&1
      "$lupd" -no-obsolete -locations none settings/SettingsPage.qml -ts "$tdir"/settings-rawfish-ir-*.ts >/dev/null 2>&1 )
    python3 - "$root/app/translations" "$tdir" <<'PYEOF'
import sys, glob, os, xml.etree.ElementTree as ET
def msgs(f):
    r = {}
    for c in ET.parse(f).getroot().iter('context'):
        n = c.find('name').text
        for m in c.iter('message'):
            t = m.find('translation')
            r[(n, m.find('source').text)] = (t.text or '') if (t is not None and t.get('type') not in ('unfinished', 'vanished', 'obsolete')) else None
    return r
repo, fresh = sys.argv[1], sys.argv[2]
bad = 0
for f in sorted(glob.glob(os.path.join(fresh, '*.ts'))):
    name = os.path.basename(f)
    want, have = msgs(f), msgs(os.path.join(repo, name))
    missing = [k for k in want if k not in have]
    gone = [k for k in have if k not in want]
    untranslated = [k for k, v in have.items() if v is None and name != 'rawfish-ir.ts']
    for k in missing: print("%s: not in the file (run scripts/update-translations.sh): %s / %r" % (name, k[0], k[1][:60])); bad = 1
    for k in gone: print("%s: no longer in the code: %s / %r" % (name, k[0], k[1][:60])); bad = 1
    for k in untranslated: print("%s: not translated: %s / %r" % (name, k[0], k[1][:60])); bad = 1
    if not (missing or gone or untranslated): print("%s: %d texts, all present%s (OK)" % (name, len(have), "" if name == 'rawfish-ir.ts' else " and translated"))
sys.exit(bad)
PYEOF
    rm -rf "$tdir"
else
    echo "translations: lupdate not installed, not checked"
fi
# QML: the syntax, with Qt 5's qmllint when installed (it checks syntax
# only: Silica's components and the names used are not known off the SDK),
# and, always, no JavaScript newer than the phone's Qt 5.6 (ES5): let,
# const, arrow functions and template strings pass on a PC and fail on the
# phone (scripts/qmlcheck.py, comments and strings skipped).
qml_files=$(ls "$root"/app/qml/*.qml "$root"/app/settings/*.qml)
qlint=$(ls /usr/lib/qt5/bin/qmllint 2>/dev/null || command -v qmllint-qt5 || true)
if [ -z "$qlint" ] && command -v qmllint >/dev/null 2>&1 && qmllint --version 2>&1 | grep -q '^qmllint 1\.'; then
    qlint=$(command -v qmllint)                    # Qt 5's (Qt 6's checks more and knows no Silica)
fi
if [ -n "$qlint" ]; then
    printf 'import QtQuick 2.0\nItem { property int a: = 1 }\n' > /tmp/indraw-qmllint-bad.qml
    if "$qlint" /tmp/indraw-qmllint-bad.qml >/dev/null 2>&1; then echo "qmllint: its self-test passed a broken file" >&2; exit 1; fi
    for f in $qml_files; do "$qlint" "$f" || { echo "qml: syntax error in $f" >&2; exit 1; }; done
    echo "qml: $(echo "$qml_files" | wc -l) files, syntax OK (qmllint)"
else
    echo "qml: qmllint (Qt 5) not installed, syntax not checked"
fi
python3 -I "$root/scripts/qmlcheck.py" --self-test || exit 1
python3 -I "$root/scripts/qmlcheck.py" $qml_files || { echo "qml: JavaScript newer than Qt 5.6 (see above)" >&2; exit 1; }
echo "qml: no let / const / => / template strings (Qt 5.6: ES5) (OK)"
# One version number for the packages and the library (RAWfish-ir 0.1.0+):
# one spec since 0.3.9-486 (rawfish-ir-all-in-one + rawfish-ir-cli-only since 0.3.9-507).
v_h=$(sed -n 's/^#define IR_VERSION "\(.*\)"/\1/p' "$root/rawfish-ir-version.h")
v_spec=$(sed -n 's/^Version: *//p' "$root/rpm/rawfish-ir.spec")
if [ "$v_h" = "$v_spec" ]; then echo "version: $v_h in rawfish-ir-version.h and the spec (OK)"
else echo "version MISMATCH: rawfish-ir-version.h $v_h, rawfish-ir.spec $v_spec" >&2; exit 1; fi
# The packages' names (0.3.9-507): no package plain "rawfish-ir" (a %files
# section without -n would build one), and rawfish-ir-all-in-one replaces it.
spec="$root/rpm/rawfish-ir.spec"
if grep -q '^%files *$' "$spec"; then echo "rawfish-ir.spec: a plain %files section builds a package named rawfish-ir (use -n rawfish-ir-all-in-one)" >&2; exit 1; fi
grep -q '^%package -n rawfish-ir-all-in-one$' "$spec" && grep -q '^Obsoletes: *rawfish-ir < ' "$spec" \
    || { echo "rawfish-ir.spec: rawfish-ir-all-in-one must exist and obsolete rawfish-ir" >&2; exit 1; }
echo "rawfish-ir.spec: packages rawfish-ir-all-in-one + rawfish-ir-cli-only (OK)"
# The former two specs must not come back (the app and its engine built
# apart could be installed at different versions).
for old in "$root/rpm/rawfish-ir-cli.spec" "$root/app/rpm/rawfish-ir-gui.spec"; do
    [ ! -e "$old" ] || { echo "$old: the packages are built by rpm/rawfish-ir.spec only" >&2; exit 1; }
done

# only a path ("%{_datadir}/...") is a %files entry put in the wrong section
# (it then runs as a command and the build fails in %install). Twice so far.
for spec in "$root/rpm/rawfish-ir.spec"; do
    bad=$(awk '/^%install/{f=1;next} /^%(files|clean|changelog|post|pre)/{f=0} f && /^%\{_/' "$spec")
    if [ -n "$bad" ]; then echo "$spec: path line(s) in %install (belong in %files):"; echo "$bad"; exit 1; fi
    echo "$(basename "$spec"): %install OK"
done

# RPM specs: a "#" after a tag on the same line is NOT a comment for rpm (it
# would read "# words" as more dependency names). Comments go on their own line.
for spec in "$root/rpm/rawfish-ir.spec"; do
    bad=$(grep -nE '^[A-Za-z]+[(A-Za-z0-9)]*:.*[[:space:]]#' "$spec" || true)   # no match = fine (set -e)
    if [ -n "$bad" ]; then echo "$spec: comment after a tag (rpm would parse it):"; echo "$bad"; exit 1; fi
done
echo "specs: no trailing comments on tag lines"

# The NDK link is not reproduced here (no Android headers): at least make sure
# that if the Android sources call libm, the build script links it (a missing
# -lm fails only in the real build, 0.47.1).
if grep -qE '\b(pow|sqrt|log|log2|exp|floor|ceil|lround|fabs|sin|cos|atan2)\(' "$root"/android/*.c; then
    grep -qE -- '-lm\b' "$root/scripts/build-android.sh" || { echo "build-android.sh: Android sources use libm but the link lacks -lm"; exit 1; }
    echo "build-android.sh: links libm (OK)"
fi

# The white balance in kelvin (android/colortemp.h, pure C): the JP2's own
# matrices and five measured whites.
# What a viewfinder frame shows of its crop (a 16:9 frame of a 4:3 sensor:
# the middle band), on the phone's real sizes.
gcc -std=c11 -Wall -Wextra -Werror -o /tmp/indraw-vf-test "$root/android/tests/viewfield_test.c" -lm
run_test /tmp/indraw-vf-test
gcc -std=c11 -Wall -Wextra -Werror -o /tmp/indraw-ct-test "$root/android/tests/colortemp_test.c" -lm
run_test /tmp/indraw-ct-test
# A RAW16 frame the HAL filled only in part (android/rawcheck.h): the Xperia
# 10 III's binned image in a full-size buffer told from a whole, dark frame.
gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -o /tmp/indraw-rawcheck-test "$root/android/tests/rawcheck_test.c"
run_test /tmp/indraw-rawcheck-test
# The HDR photo's merge (android/hdrmerge.h): a synthetic scene in five
# short frames and one long, shifted, noisy, an object moving in one;
# with the address and undefined-behaviour checks, then with the thread
# checker (the alignment and the merge run on several threads).
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I "$root/android" -o /tmp/indraw-hdrmerge-test "$root/android/tests/hdrmerge_test.c" -lpthread -lm
run_test /tmp/indraw-hdrmerge-test
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g -fsanitize=thread \
    -I "$root/android" -o /tmp/indraw-hdrmerge-tsan "$root/android/tests/hdrmerge_test.c" -lpthread -lm
out=$(/tmp/indraw-hdrmerge-tsan 2>&1) || { printf '%s\n' "$out"; echo "FAILED: hdrmerge under TSan" >&2; exit 1; }
if printf '%s\n' "$out" | grep -q "ThreadSanitizer"; then printf '%s\n' "$out"; echo "FAILED: hdrmerge: a data race (TSan)" >&2; exit 1; fi
echo "hdrmerge: no data race (TSan)"

# Its frames asked in one burst (android/rawseries.h): images and results given by
# two threads, in any order, some missing.
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I "$root/android" -o /tmp/indraw-rawseries-test "$root/android/tests/rawseries_test.c" -lpthread
run_test /tmp/indraw-rawseries-test
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g -fsanitize=thread \
    -I "$root/android" -o /tmp/indraw-rawseries-tsan "$root/android/tests/rawseries_test.c" -lpthread
out=$(/tmp/indraw-rawseries-tsan 2>&1) || { printf '%s\n' "$out"; echo "FAILED: rawseries under TSan" >&2; exit 1; }
if printf '%s\n' "$out" | grep -q "ThreadSanitizer"; then printf '%s\n' "$out"; echo "FAILED: rawseries: a data race (TSan)" >&2; exit 1; fi
echo "rawseries: no data race (TSan)"
# Its development into the JPG's frame (android/hdrrender.h, demosaic.h):
# colours, tone mapping, crop, tiles, threads; the same two ways.
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I "$root/android" -o /tmp/indraw-hdrrender-test "$root/android/tests/hdrrender_test.c" -lpthread -lm
run_test /tmp/indraw-hdrrender-test
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g -fsanitize=thread \
    -I "$root/android" -o /tmp/indraw-hdrrender-tsan "$root/android/tests/hdrrender_test.c" -lpthread -lm
out=$(/tmp/indraw-hdrrender-tsan 2>&1) || { printf '%s\n' "$out"; echo "FAILED: hdrrender under TSan" >&2; exit 1; }
if printf '%s\n' "$out" | grep -q "ThreadSanitizer"; then printf '%s\n' "$out"; echo "FAILED: hdrrender: a data race (TSan)" >&2; exit 1; fi
echo "hdrrender: no data race (TSan)"
# The 35 mm-equivalent focal length by the diagonal (android/focal35.h),
# against the Xperia 10 III's four cameras.
gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -o /tmp/indraw-focal35-test "$root/android/tests/focal35_test.c" -lm
run_test /tmp/indraw-focal35-test

# The lens distortion model and its remap (android/lensdist.h, pure C), with
# every shipped file; then the CLI's correction of the photos (lensfix.c:
# a JPEG corrected in place, its Exif kept, a new thumbnail); then the
# controller's hold of the "written" events of the files it corrects (two
# threads: also under ThreadSanitizer).
gcc -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror \
    -o /tmp/indraw-lensdist-test "$root/android/tests/lensdist_test.c" -lm
(cd "$root" && run_test /tmp/indraw-lensdist-test android/data/lens-distortion/*.json)
gcc -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror -I "$root/sailfish" \
    -o /tmp/indraw-lensfix-test "$root/sailfish/tests/lensfix_test.c" "$root/sailfish/lensfix.c" "$root/sailfish/yuvjpeg.c" \
    "$root/android/exifwrite.c" -ljpeg -lpthread -lm
run_test /tmp/indraw-lensfix-test
# The filters' effects in one pass (looks.c: the bleach bypass, the vignette,
# ...); their threads also under ThreadSanitizer.
for san in address,undefined thread; do
    gcc -std=c11 -O1 -g -fsanitize=$san -fno-sanitize-recover=all -Wall -Wextra -Werror -I "$root/sailfish" \
        -o /tmp/indraw-looks-test "$root/sailfish/tests/looks_test.c" "$root/sailfish/looks.c" "$root/sailfish/super8.c" "$root/sailfish/leaks.c" "$root/sailfish/tones.c" "$root/sailfish/grain.c" -lpthread -lm
    run_test /tmp/indraw-looks-test
done
# The Super 8 film (super8.c): its simulation (the same from the same seed,
# each event in its proportion) and one pixel of it.
gcc -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror -I "$root/sailfish" \
    -o /tmp/indraw-super8-test "$root/sailfish/tests/super8_test.c" "$root/sailfish/super8.c" -lm
run_test /tmp/indraw-super8-test
# The Rolapoid filter: its settings file, its colours (rolapoid.c), the photo
# in its card (rolapoid_photo.c); its threads also under ThreadSanitizer.
for san in address,undefined thread; do
    gcc -std=c11 -O1 -g -fsanitize=$san -fno-sanitize-recover=all -Wall -Wextra -Werror -I "$root/sailfish" \
        -o /tmp/indraw-rolapoid-test "$root/sailfish/tests/rolapoid_test.c" "$root/sailfish/rolapoid.c" "$root/sailfish/rolapoid_photo.c" -ljpeg -lpthread -lm
    run_test /tmp/indraw-rolapoid-test
done
# The light leaks (leaks.c): their simulation and one pixel of them.
gcc -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror -I "$root/sailfish" \
    -o /tmp/indraw-leaks-test "$root/sailfish/tests/leaks_test.c" "$root/sailfish/leaks.c" -lm
run_test /tmp/indraw-leaks-test
# The toning (sepia among its toners) and the split toning (tones.c; patches 0589, 0611).
gcc -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror -I "$root/sailfish" \
    -o /tmp/indraw-tones-test "$root/sailfish/tests/tones_test.c" "$root/sailfish/tones.c" -lm
run_test /tmp/indraw-tones-test
# The film grain: the tile, its levels, the readings, the weights (grain.c; patch 0611).
gcc -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror -I "$root/sailfish" \
    -o /tmp/indraw-grain-test "$root/sailfish/tests/grain_test.c" "$root/sailfish/grain.c" -lpthread -lm
run_test /tmp/indraw-grain-test
# Haze removal, contrast, vibrance and saturation (android/adjust.h, sailfish/adjust.c).
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -o /tmp/indraw-adjust-test "$root/sailfish/tests/adjust_test.c" "$root/sailfish/adjust.c" -lpthread -lm
run_test /tmp/indraw-adjust-test
# The user's white asked of the camera for our JPG (android/photowhite.h).
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -I "$root/android" \
    -o /tmp/indraw-photowhite-test "$root/android/tests/photowhite_test.c" -lpthread -lm
run_test /tmp/indraw-photowhite-test
# The colour shading fix of our JPG: the description, the factors, a frame (colourfix.c; patch 0617).
gcc -std=c11 -D_GNU_SOURCE -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror -I "$root/sailfish" \
    -o /tmp/indraw-colourfix-test "$root/sailfish/tests/colourfix_test.c" "$root/sailfish/colourfix.c" -lpthread -lm
run_test /tmp/indraw-colourfix-test
for san in address,undefined thread; do
    gcc -std=c11 -O1 -g -fsanitize=$san -fno-sanitize-recover=all -Wall -Wextra -Werror -o /tmp/indraw-written-test \
        "$root/sailfish/tests/written_test.c" "$root/sailfish/controller.c" "$root/sailfish/ctl_exposure.c" \
        "$root/sailfish/ctl_focus.c" "$root/sailfish/ctl_view.c" "$root/sailfish/ctl_shoot.c" -lpthread -lm
    run_test /tmp/indraw-written-test
done

# The measured lens-shading calibration (android/shading.h, pure C): the
# JP2's own file, parsing, interpolation, dosing.
gcc -std=c11 -Wall -Wextra -Werror -o /tmp/indraw-shading-test "$root/android/tests/shading_test.c" -lm
(cd "$root" && run_test /tmp/indraw-shading-test)

# Building a calibration from flat-field DNGs (android/shading_build.h): write
# synthetic flats with the real dng_write(), read them back, assemble, round
# trip -- also exercises the DNG writer's pixels and GainMap.
gcc -std=c11 -Wall -Wextra -Werror -o /tmp/indraw-shading-build-test "$root/android/tests/shading_build_test.c" "$root/android/dngwrite.c" -lm
run_test /tmp/indraw-shading-build-test

# The DNG saved with a JPG: its description and name made the JPG's.
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -fsanitize=address,undefined -o /tmp/indraw-dngpair-test "$root/sailfish/tests/dngpair_test.c" "$root/android/dngwrite.c" -lm
run_test /tmp/indraw-dngpair-test

# What Develop's Saves teach: develop-values.txt, also edited by hand.
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -fsanitize=address,undefined -o /tmp/indraw-devvalues-test "$root/sailfish/tests/devvalues_test.c" -lm
run_test /tmp/indraw-devvalues-test

# Develop's formulas (android/devtone.h, devfinish.h): against darktable's own
# results, the zones; its threads also under the thread checker.
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I "$root/android" -o /tmp/indraw-devtone-test "$root/android/tests/devtone_test.c" -lpthread -lm
run_test /tmp/indraw-devtone-test
# The rooms between the zones' sliders: HdrTuner.qml's table is the one tested here.
rooms=$(/tmp/indraw-devtone-test --rooms)
grep -qF "zoneRoom: [$rooms]" "$root/app/qml/HdrTuner.qml" || { echo "FAILED: HdrTuner.qml's zoneRoom is not devtone_test's ROOMS: [$rooms]" >&2; exit 1; }
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g -fsanitize=thread \
    -I "$root/android" -o /tmp/indraw-devtone-tsan "$root/android/tests/devtone_test.c" -lpthread -lm
out=$(/tmp/indraw-devtone-tsan 2>&1) || { printf '%s\n' "$out"; echo "FAILED: devtone under TSan" >&2; exit 1; }
if printf '%s\n' "$out" | grep -q "ThreadSanitizer"; then printf '%s\n' "$out"; echo "FAILED: devtone: a data race (TSan)" >&2; exit 1; fi
echo "devtone: no data race (TSan)"

# A DNG of ours read back, to be developed again: also cut and changed ones.
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I "$root/android" -o /tmp/indraw-dngread-test "$root/android/tests/dngread_test.c" "$root/android/dngwrite.c" "$root/android/exifwrite.c" -lm
run_test /tmp/indraw-dngread-test

# The preview's YUV -> RGB: pixel-exact with the per-pixel reference.
gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -o /tmp/indraw-yuv-test "$root/android/tests/yuv_test.c"
run_test /tmp/indraw-yuv-test

# The Exif merge: the HAL's APP1 kept (entries, byte order, thumbnail), ours
# replacing or adding, under the sanitizers.
gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -fsanitize=address,undefined -o /tmp/indraw-exif-test \
    "$root/android/tests/exif_test.c" "$root/android/exifwrite.c" -I "$root/android" -lm
run_test /tmp/indraw-exif-test

# The engine's longest event line (vfmeter: line[2600]) must fit the
# controller's reader line (line[4096]) with room: a line longer than the
# reader's buffer is cut in silence.
eng=$(grep -o 'char line\[[0-9]*\], \*p, \*end;' "$root/android/rawfish-ir.c" | grep -o '[0-9]*' | sort -n | tail -1)
ctl=$(grep -o 'char buf\[4096\], line\[[0-9]*\]' "$root/sailfish/controller.c" | grep -o 'line\[[0-9]*' | grep -o '[0-9]*')
if [ -n "$eng" ] && [ -n "$ctl" ] && [ "$eng" -lt "$ctl" ]; then echo "event line: engine $eng < controller $ctl (OK)"; else echo "event line: engine '$eng' vs controller '$ctl': NOT OK"; exit 1; fi

# The shipped device profiles: valid JSON, a match block, every key known to
# the CLI's override checker (sailfish/rawfish-ir.c k_ov_fields / k_ov_struct).
python3 - "$root" <<'PYEOF'
import json, glob, re, sys
root = sys.argv[1]
src = open(root + "/sailfish/rawfish-ir.c").read()
known = set(re.findall(r'\{ "([a-z_]+)",\s+\d', src))
blk = src[src.index("k_ov_struct[]"):src.index("NULL };", src.index("k_ov_struct[]"))]
known |= set(re.findall(r'"([a-z_]+)"', blk))
bad = 0
for f in sorted(glob.glob(root + "/android/data/device-profiles/*.json")):
    d = json.load(open(f))
    def keys(o):
        if isinstance(o, dict):
            for k, v in o.items():
                yield k
                yield from keys(v)
        elif isinstance(o, list):
            for v in o: yield from keys(v)
    unk = [k for k in keys(d) if not k.startswith("_") and k not in known]
    if "match" not in d or unk:
        print("device profile %s: %s" % (f.split("/")[-1], "no match block" if "match" not in d else "unknown keys %s" % unk)); bad = 1
if not bad: print("device profiles: OK (%d, valid, known keys)" % len(glob.glob(root + "/android/data/device-profiles/*.json")))
sys.exit(bad)
PYEOF

# g.lock is not reentrant: taking it twice in one function deadlocks the
# camera at the first frame (0.47.15). A straight-line scan, fast and crude:
# a lock re-taken in the other arm of an if carries "lockcheck: branch".
awk -f "$root/scripts/lockcheck.awk" "$root/android/rawfish-ir.c" || { echo "android/rawfish-ir.c: the lock contract is broken (see above)"; exit 1; }
# ... and the checker still catches each of its three rules on a bad sample.
printf 'static void a(void)\n{\n    pthread_mutex_lock(&g.out_lock);\n    pthread_mutex_lock(&g.lock);\n}\nstatic void b(void)\n{\n    int fd = g.stream_fd;\n}\nstatic void c(void)\n{\n    pthread_mutex_lock(&g.lock);\n    pthread_mutex_lock(&g.lock);\n}\n' > /tmp/indraw-lockcheck-bad.c
n_bad=$(awk -f "$root/scripts/lockcheck.awk" /tmp/indraw-lockcheck-bad.c | wc -l)
[ "$n_bad" -eq 3 ] || { echo "lockcheck.awk: its self-test found $n_bad of 3 faults" >&2; exit 1; }
echo "android/rawfish-ir.c: lock contract OK (g.lock not re-taken, order g.lock -> out_lock, descriptors under out_lock; checker self-test 3/3)"

# A "(64bit)" provide named outside an "%ifarch aarch64" block breaks the
# 32-bit package (armv7hl: "nothing provides ...(64bit)", 0.47.24).
for spec in "$root/rpm/rawfish-ir.spec"; do
    awk '/^%ifarch aarch64/ { a = 1; next } /^%(else|endif)/ { a = 0; next }
         /^(Requires|BuildRequires|Provides)/ && /\(64bit\)/ && !a { print FILENAME ":" FNR ": " $0; bad = 1 }
         END { exit bad }' "$spec" || { echo "specs: a (64bit) dependency outside %ifarch aarch64"; exit 1; }
done
echo "specs: 64-bit dependency names only in %ifarch aarch64 (OK)"

# The names the QML files use of our own objects: a handler "onFooChanged" whose
# foo no longer exists stops the whole interface from loading (a white page, no
# log: patches 0737 to 0744), a member that is gone fails when it is reached.
# qmllint reads the syntax only.
python3 - "$root" <<'PYEOF3' || exit 1
import re, sys, glob, os
root = sys.argv[1]
def code(t):
    t = re.sub(r'/\*.*?\*/', lambda m: '\n' * m.group(0).count('\n'), t, flags=re.S)
    t = re.sub(r'"(?:\\.|[^"\\\n])*"', '""', t)
    return re.sub(r'//[^\n]*', '', t)
def names(t):
    return set(re.findall(r'\bproperty\s+[\w<>.]+\s+(\w+)', t)) | set(re.findall(r'\b(?:function|signal)\s+(\w+)', t))
qml = {f: code(open(f).read()) for f in glob.glob(root + "/app/qml/*.qml")}
head = re.sub(r'/\*.*?\*/', '', open(root + "/app/rawfish-ir-preview.h").read(), flags=re.S)
cpp = set(re.findall(r'Q_PROPERTY\(\s*[\w:<>]+\s+(\w+)', head)) | set(re.findall(r'\b(\w+)\s*\([^;{}]*\)\s*(?:const\s*)?(?:override\s*)?[;{]', head))
menu = names(qml[root + "/app/qml/SettingsMenu.qml"]) | names(qml[root + "/app/qml/rawfish-ir.qml"])   # its type, and what the page adds to it
item = {"visible", "width", "height", "x", "y", "opacity", "enabled", "parent", "z", "forceActiveFocus", "mapToItem", "mapFromItem", "grabToImage", "data", "children"}
qt = {"available", "count", "currentIndex", "position", "reading", "text", "visible", "width", "height", "opacity", "enabled", "status", "state",
      "active", "value", "applicationActive", "orientation", "contentX", "contentY", "running", "pressed", "source", "model",
      "data"}                                    # dataChanged, a list model's signal
every = set().union(cpp, *(names(t) for t in qml.values()))
bad = []
for f, t in sorted(qml.items()):
    for m in re.finditer(r'\bon([A-Z]\w*)Changed\s*:', t):
        n = m.group(1)[0].lower() + m.group(1)[1:]
        if n not in every and n + "Changed" not in every and n not in qt: bad.append((f, m.start(), m.group(0).strip(" :")))
    for m in re.finditer(r'\b(settingsMenu|menu|viewfinder)\.(\w+)', t):
        if t[:m.start()].endswith("."): continue                       # another object's own "menu"
        if m.group(1) == "menu" and os.path.basename(f) not in ("SettingsMenu.qml", "FiltersPanel.qml"): continue
        if m.group(2) not in (cpp if m.group(1) == "viewfinder" else menu) | item: bad.append((f, m.start(), m.group(0)))
for f, at, what in bad: print("%s:%d: %s: no such name" % (os.path.basename(f), qml[f].count("\n", 0, at) + 1, what))
if bad: sys.exit(1)
print("qml: the handlers and the members used of the menu and the viewfinder exist (OK)")
PYEOF3
# rawfish-ir.conf's keys (app/conftable.h, 0.3.11): the table coherent, its
# defaults passing their own checks, the example written from it reading
# back as the table, and no '#' comment in it (QSettings takes only ';').
gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -o /tmp/indraw-conftable-test "$root/app/tests/conftable_test.c" \
    || { echo "app/conftable.h: the host test does not build"; exit 1; }
/tmp/indraw-conftable-test || { echo "app/conftable.h: the table is not coherent (see above)"; exit 1; }

# No thread_local variables in the app (app/capturelist.h, CaptureNames, says why). The
# comments may name them: they are taken away first.
python3 - "$root" <<'PYEOFT' || exit 1
import glob, re, sys
bad = []
for f in glob.glob(sys.argv[1] + "/app/*.cpp") + glob.glob(sys.argv[1] + "/app/*.h"):
    code = re.sub(r'/\*.*?\*/|//[^\n]*', '', open(f).read(), flags=re.S)
    if re.search(r'\b(thread_local|__thread)\b', code): bad.append(f)
if bad: sys.exit("thread_local in the app, it would crash on the phone (app/capturelist.h): " + ", ".join(bad))
PYEOFT

# The gallery's list of captures (app/capturelist.cpp), 10000 of them included: Qt code,
# tested where Qt 5's headers and moc are installed.
moc5=$(ls /usr/lib/qt5/bin/moc 2>/dev/null || command -v moc-qt5 || true)
if [ -n "$moc5" ] && pkg-config --exists Qt5Core Qt5Test 2>/dev/null; then
    cldir=$(mktemp -d)
    "$moc5" "$root/app/capturelist.h" -o "$cldir/moc_capturelist.cpp"
    "$moc5" "$root/app/capturelist.cpp" -o "$cldir/capturelist.moc"
    # shellcheck disable=SC2046
    g++ -std=c++11 -Wall -Wextra -Werror -fPIC -g -fsanitize=address,undefined -I "$cldir" -I "$root/app" $(pkg-config --cflags Qt5Core Qt5Test) \
        -o "$cldir/test" "$root/app/tests/capturelist_test.cpp" "$root/app/capturelist.cpp" "$cldir/moc_capturelist.cpp" $(pkg-config --libs Qt5Core Qt5Test) \
        || { echo "app/capturelist.cpp: the host test does not build"; exit 1; }
    "$cldir/test" || exit 1
    rm -rf "$cldir"
else
    echo "app/capturelist.cpp: Qt 5 (Core, Test, moc) not installed, not tested"
fi

# Every key the interface reads or writes by name is in the table (it then
# has a section); a key not there would be dropped from the file at the
# next start. (The cameras' keys are named "camera_N/..." by the menu.)
python3 - "$root" <<'PYEOF2' || exit 1
import re, sys, glob
root = sys.argv[1]
tab = open(root + "/app/conftable.h").read()
known = {k for s, k in re.findall(r'\{ "([a-z_]*)", "([A-Za-z0-9_]+)", (?:NULL|")', tab) if s and s != "camera"}
cpp = open(root + "/app/rawfish-ir-preview.cpp").read()
used = set()
for f in glob.glob(root + "/app/qml/*.qml"):
    used |= set(re.findall(r'\b(?:setting|save|num|pick|setSetting|removeSetting)\("([A-Za-z0-9_]+)"', open(f).read()))
    used |= set(re.findall(r'"(captureSize\w*)"', open(f).read()))      # named through a function (formatSizeKey)
used |= set(re.findall(r'confKey\(QStringLiteral\("([A-Za-z0-9_]+)"\)\)', cpp))
bad = sorted(k for k in used if k not in known)
if bad: print("rawfish-ir.conf: keys used by the interface but not in app/conftable.h: %s" % bad); sys.exit(1)
print("rawfish-ir.conf: every key the interface uses is in app/conftable.h (%d keys)" % len(used))
PYEOF2

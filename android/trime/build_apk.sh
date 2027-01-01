#!/bin/bash
# 从源码编出带 AI 重排的 Trime APK（arm64-v8a）：
#   本目录的 Trime 源码（硬分叉自上游 ad5a14be）+ 应用内推理服务 libsuzu_ai_service.so（由 core/ 构建）→ Gradle → 签名。客户端与输入引擎都编进 libsuzu_jni.so，由 Gradle 的 CMake 一并编译
# 用法：android/trime/build_apk.sh [输出.apk]
# 前提：JDK 17（brew install openjdk@17）、Android SDK（Gradle 会自动装平台）、NDK r28c（Trime 与推理部分共用）、
#       Rust（rustup，编语音识别引擎）、CMake 3.31.6 的官方预编译包、签名密钥（见 sign_apk.sh）。
# 路径都可以用环境变量覆盖：工作目录 WORK 默认是仓库旁边的 rime-android-port/；CMake 在 IME_DEPS（默认 ~/Dev/ime-deps）；NDK 在 Android SDK 的 ndk/28.2.13676358；推理部分的 CMake 构建目录 HOST_BUILD 默认是 WORK 下的 build_host（见第 2 步）。
set -euo pipefail

REPO="$(cd "$(dirname "$0")/../.." && pwd)"
W="${WORK:-$(dirname "$REPO")/rime-android-port}"
IME_DEPS="${IME_DEPS:-$HOME/Dev/ime-deps}"
NDK="${NDK:-$HOME/Library/Android/sdk/ndk/28.2.13676358}"
JAVA_HOME="${JAVA_HOME:-/opt/homebrew/opt/openjdk@17}"
CMAKE_DIR="${CMAKE_DIR:-$IME_DEPS/cmake-3.31.6-macos-universal/CMake.app/Contents}"
OUT="${1:-$W/apk_work/trime-mod.apk}"
SRC="$REPO/android/trime"
STRIP="$NDK/toolchains/llvm/prebuilt/darwin-x86_64/bin/llvm-strip"
# 推理部分的指令集：默认通用版（约 2018 年以后的 arm64）；只装自己手机时可换成更高的，
# 如骁龙 8 Gen 2 用 ARM_ARCH=armv8.6-a+dotprod+fp16+i8mm（没有 i8mm 的芯片运行会直接崩溃）
ARM_ARCH="${ARM_ARCH:-armv8.2-a+dotprod+fp16}"

# 1. 版本与方案资源
printf 'sdk.dir=%s\ncmake.dir=%s\n' "$HOME/Library/Android/sdk" "$CMAKE_DIR" > "$SRC/local.properties"
# 版本名：应用版本 + 本仓库提交，工作区有未提交改动时加 -dirty
REV="$(git -C "$REPO" rev-parse --short HEAD)"
git -C "$REPO" diff --quiet HEAD -- android core input-core shared 2>/dev/null || { REV="$REV-dirty"; echo "警告：android/、core/、input-core/ 或 shared/ 有未提交的改动，版本名带 -dirty"; }
APP_VERSION="$(sed -n 's/^ *versionName = "\(.*\)"/\1/p' "$SRC/app/build.gradle.kts")"   # 应用版本只在 app/build.gradle.kts 里改
export BUILD_VERSION_NAME="v$APP_VERSION-$REV"

# 方案与默认词库包：rime-suzu 的固定提交（rime-suzu.ref）导出后生成 assets；
# RIME_SUZU_REF=worktree 时直接用 rime-suzu 工作区（开发用，有未提交改动会警告）
RIME_SUZU="${RIME_SUZU:-$(dirname "$REPO")/rime-suzu}"
RIME_SUZU_REF="${RIME_SUZU_REF:-$(cat "$SRC/rime-suzu.ref")}"
[[ -d "$RIME_SUZU/.git" ]] || git clone -q https://github.com/1zumiii/rime-suzu.git "$RIME_SUZU"
RS="$(mktemp -d)"; trap 'rm -rf "$RS"' EXIT
if [[ "$RIME_SUZU_REF" == worktree ]]; then
  RS_REV="$(git -C "$RIME_SUZU" rev-parse --short HEAD)"
  if ! git -C "$RIME_SUZU" diff --quiet HEAD; then RS_REV="$RS_REV-dirty"; echo "警告：rime-suzu 工作区有未提交的改动，APK 来源记为 $RS_REV"; fi
  rsync -a --exclude=.git/ "$RIME_SUZU"/ "$RS"/
else
  git -C "$RIME_SUZU" cat-file -e "$RIME_SUZU_REF^{commit}" 2>/dev/null || git -C "$RIME_SUZU" fetch -q origin
  git -C "$RIME_SUZU" archive "$RIME_SUZU_REF" | tar -x -C "$RS"
  RS_REV="$(git -C "$RIME_SUZU" rev-parse --short "$RIME_SUZU_REF")"
fi
python3 -I "$SRC/gen_assets.py" --rime-suzu "$RS" --assets "$SRC/app/src/main/assets" --pack "${PACK:-frost}" --pack-out "$W/dict-packs" \
  --sources "suzu-ime $REV" "rime-suzu $RS_REV"

# 2. 应用内推理服务（由 core/ 交叉编译；客户端已并进 libsuzu_jni.so，不构建 rime_llm_client）
# 构建目录默认是 $W/build_host。CMake 缓存记着源码目录，同一父目录下的另一个 git worktree 也会用到这个工作目录，
# 缓存属于别的工作树时 CMake 会拒绝配置，所以改用带源码路径散列的构建目录。可用 HOST_BUILD 指定
if [[ -z "${HOST_BUILD:-}" ]]; then
  HOST_BUILD="$W/build_host"
  CACHED_SRC="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$HOST_BUILD/CMakeCache.txt" 2>/dev/null || true)"
  if [[ -n "$CACHED_SRC" && "$CACHED_SRC" != "$REPO/core" ]]; then
    HOST_BUILD="$W/build_host-$(printf '%s' "$REPO/core" | git hash-object --stdin)"
    echo "提示：$W/build_host 属于 ${CACHED_SRC}，本工作树改用 $HOST_BUILD"
  fi
fi
# 语音识别引擎（Rust），单独编成静态库
TINYASR="$("$REPO/core/voice/tinyasr/build.sh" "$W" | tail -1)"
cmake -S "$REPO/core" -B "$HOST_BUILD" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30 -DCMAKE_BUILD_TYPE=Release \
  -DSUZU_ANDROID_ARM_ARCH="$ARM_ARCH" -DSUZU_BUILD_DAEMON=ON -DSUZU_TINYASR_LIB="$TINYASR" >/dev/null
cmake --build "$HOST_BUILD" --target suzu_ai_service suzu_voice_jni -j8
JL="$SRC/app/src/main/jniLibs/arm64-v8a"; mkdir -p "$JL"
# 旧版本残留不能打进包里：librime_llm.so 已并进 libsuzu_jni.so，librimellmd.so、librimellm_service.so 是改名前的产物，
# libsuzud.so 是已取消的 Shizuku 推理方式用的
rm -f "$JL/librime_llm.so" "$JL/librimellmd.so" "$JL/librimellm_service.so" "$JL/libsuzud.so"
# 由独立进程 :suzu_ai 加载
"$STRIP" --strip-unneeded -o "$JL/libsuzu_ai_service.so" "$HOST_BUILD/libsuzu_ai_service.so"
# 由独立进程 :suzu_voice 加载
"$STRIP" --strip-unneeded -o "$JL/libsuzu_voice_jni.so" "$HOST_BUILD/libsuzu_voice_jni.so"

# 3. Gradle（只编 arm64；未签名）
( cd "$SRC" && JAVA_HOME="$JAVA_HOME" PATH="$JAVA_HOME/bin:$PATH" ANDROID_HOME="$HOME/Library/Android/sdk" BUILD_ABI=arm64-v8a \
    ./gradlew assembleRelease --no-daemon --console=plain )

# 4. 对齐 + 签名
mkdir -p "$(dirname "$OUT")"
APK_DIR="$SRC/app/build/outputs/apk/release"
APK_NAME="$(python3 - "$APK_DIR/output-metadata.json" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as metadata:
    outputs = json.load(metadata)["elements"]
if len(outputs) != 1:
    raise SystemExit("Expected one Android release APK")
print(outputs[0]["outputFile"])
PY
)"
"$REPO/android/trime/sign_apk.sh" "$APK_DIR/$APK_NAME" "$OUT"
echo "完成：$OUT"

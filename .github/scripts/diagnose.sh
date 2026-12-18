#!/usr/bin/env bash
# pakai: diagnose.sh log1 [log2 ...]  -> cetak kode error spesifik + saran, tulis ke Step Summary
LOGS=("$@"); S="${GITHUB_STEP_SUMMARY:-/dev/stdout}"; found=0
hit(){ # kode | regex | judul | saran
  local code="$1" re="$2" title="$3" fix="$4" m
  m=$(grep -hE -m6 "$re" "${LOGS[@]}" 2>/dev/null) || return 0
  found=1
  echo "::error title=$code $title::$(echo "$m" | head -1 | cut -c1-200)"
  { echo "### ❌ $code — $title"; echo '```'; echo "$m"; echo '```'; echo "**Saran:** $fix"; echo; } >> "$S"
}
echo "## Diagnosa build" >> "$S"
hit E01 "SDK location not found"                          "Android SDK tidak terdeteksi"       "Pastikan step setup-android sukses & ANDROID_HOME ter-set."
hit E02 "E02:|NDK .*(not found|did not have a source.properties)|No version of NDK" "NDK tidak ada" "Pasang NDK: sdkmanager \"ndk;26.3.11579264\" lalu set ANDROID_NDK_HOME."
hit E04 "License for package .* not accepted|licenses? .*not accepted" "Lisensi SDK belum diterima" "Jalankan: yes | sdkmanager --licenses"
hit E10 "^e: (file://)?.*\.kt"                            "Error kompilasi Kotlin"             "Lihat file:baris di atas; biasanya import/nama API salah."
hit E11 "alsad\.c:[0-9]+:[0-9]+: (fatal )?error"          "Error kompilasi daemon C"           "Perbaiki baris yang ditunjuk di alsad.c (header NDK mungkin beda dari glibc)."
hit E12 "Compose Compiler.*requires Kotlin|compatible version of Kotlin" "Versi Compose/Kotlin tidak cocok" "Samakan kotlinCompilerExtensionVersion dengan versi Kotlin (1.5.14 ↔ 1.9.24)."
hit E20 "Could not (resolve|GET|HEAD)|Connection (reset|refused)|timed out|UnknownHostException" "Gagal unduh dependency" "Masalah jaringan/repo; jalankan ulang. Periksa repositories google()/mavenCentral()."
hit E30 "Manifest merger failed|AndroidManifest.xml.*(error|Error)" "Error AndroidManifest"   "Cek atribut manifest di baris yang ditunjuk."
hit E31 "AAPT: error|Android resource linking failed|resource .* not found" "Error resource"      "Cek tema/resource yang dirujuk."
hit E32 "Duplicate class|Duplicate resources"             "Duplikasi class/resource"           "Hapus dependency ganda."
hit E40 "OutOfMemoryError|Metaspace|GC overhead"          "Kehabisan memori"                   "Naikkan org.gradle.jvmargs di gradle.properties (mis. -Xmx3g)."
hit E41 "Unsupported class file major version|requires Java|Java version"  "Versi Java tidak cocok" "Pakai JDK 17 (setup-java)."
hit E42 "Minimum supported Gradle version|requires Gradle|Gradle version .* is required" "Versi Gradle tidak cocok" "AGP 8.5.2 butuh Gradle ≥ 8.7."
hit E43 "Plugin .* was not found|plugin \[id:"            "Plugin Gradle tidak ditemukan"      "Cek versi plugin di build.gradle.kts & repository pluginManagement."
hit E50 "E50:"                                            "libalsad.so tidak ada di APK"       "Pastikan build-daemon.sh sukses dan jniLibs ikut ter-package."
if [ $found = 0 ]; then
  { echo "### ⚠ Tidak ada pola yang dikenal. Baris kegagalan Gradle:"; echo '```';
    grep -hE -A12 "What went wrong" "${LOGS[@]}" 2>/dev/null | head -40; echo '```'
    echo "Unduh artifact **build-logs** untuk log lengkap."; } >> "$S"
  echo "::error title=E99 Penyebab tidak dikenali::lihat Step Summary & artifact build-logs"
fi
exit 0

#!/bin/bash
# usage: run_decomp.sh out.c addr...
# GHIDRA: Ghidra install folder; the project lives in analysis/ghidra (see the top-level README)
export JAVA_HOME="${JAVA_HOME:-C:/Program Files/Android/Android Studio/jbr}"
GHIDRA=${GHIDRA:-/c/Tools/ghidra_12.2_PUBLIC}
A=$(cd "$(dirname "$0")" && pwd -W 2>/dev/null || pwd)
"$GHIDRA/support/analyzeHeadless.bat" "$A/ghidra" psobb -process ${PROG:-PsoBB_clean.exe} -noanalysis -readOnly -scriptPath "$A/scripts" -postScript DecompXrefs.java "$A/out/$1" "${@:2}" > decomp.log 2>&1
grep -E "ERROR" decomp.log | head -5

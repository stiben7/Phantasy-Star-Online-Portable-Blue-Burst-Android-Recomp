#!/bin/bash
# usage: run_decomp.sh out.c addr...
export JAVA_HOME="C:/Program Files/Android/Android Studio/jbr"
/c/Tools/ghidra_12.2_PUBLIC/support/analyzeHeadless.bat "C:/Users/wehng/PSOBB-Android/analysis/ghidra" psobb -process ${PROG:-PsoBB_clean.exe} -noanalysis -readOnly -scriptPath "C:/Users/wehng/PSOBB-Android/analysis/scripts" -postScript DecompXrefs.java "C:/Users/wehng/PSOBB-Android/analysis/out/$1" "${@:2}" > decomp.log 2>&1
grep -E "ERROR" decomp.log | head -5

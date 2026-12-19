#!/bin/bash
# Builds Web/site/feedbust.wasm from the plugin's DSP sources. Needs Emscripten (emcc) on PATH.
set -e
cd "$(dirname "$0")"
R=../external/rnnoise
OBJ=build-wasm; mkdir -p $OBJ
for f in celt_lpc denoise kiss_fft nnet nnet_default parse_lpcnet_weights pitch rnn rnnoise_tables rnnoise_data; do
  [ $OBJ/$f.o -nt $R/src/$f.c ] || emcc -O3 -flto -w -I$R/include -I$R/src -DDISABLE_DEBUG_FLOAT -c $R/src/$f.c -o $OBJ/$f.o
done
em++ -O3 -flto -std=c++17 -fno-exceptions -fno-rtti -Ishim -I../Source -I$R/include \
  wasm/feedbust_wasm.cpp $OBJ/*.o \
  -sSTANDALONE_WASM=1 --no-entry -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=33554432 -sSTACK_SIZE=1048576 \
  -sFILESYSTEM=0 -sASSERTIONS=0 \
  -o site/feedbust.wasm
ls -la site/feedbust.wasm

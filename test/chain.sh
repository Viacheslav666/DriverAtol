#!/bin/bash
cd /workspace/atol-final-v5/test
L=../libru_atol_drivers_fptr1c_v10_x.so
echo "[$(date +%T)] start full600"; ./go.sh v5full600 $L full600.txt 0
echo "[$(date +%T)] start otradny v5"; ./go.sh v5otradny $L otradny.txt 0
echo "[$(date +%T)] start otradny v3 (control)"; ./go.sh v3otradny /workspace/atol-bpo-repack/proxy-v3/libru_atol_drivers_fptr1c_v10_x.so otradny.txt 0
echo "[$(date +%T)] start rescue100 (forced rescue path)"; ./go.sh v5rescue100 $L rescue100.txt 1
echo "[$(date +%T)] CHAIN_DONE"

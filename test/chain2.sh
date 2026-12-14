#!/bin/bash
cd /workspace/atol-final-v5/test
while ! grep -q CHAIN_DONE chain.log; do sleep 20; done
echo "[$(date +%T)] start otradny500 v3 (control)"; ./go.sh v3otradny500 /workspace/atol-bpo-repack/proxy-v3/libru_atol_drivers_fptr1c_v10_x.so otradny500.txt 0
echo "[$(date +%T)] start otradny500 v5"; ./go.sh v5otradny500 ../libru_atol_drivers_fptr1c_v10_x.so otradny500.txt 0
echo "[$(date +%T)] CHAIN2_DONE"

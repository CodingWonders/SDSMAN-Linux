#!/bin/bash

for target in motif qt gtk; do
	cmake --fresh -S clients/$target -B build/$target -DCMAKE_BUILD_TYPE=Release
	cmake --build build/$target -j$(nproc)
done

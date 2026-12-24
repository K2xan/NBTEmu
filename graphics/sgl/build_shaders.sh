#!/bin/bash
# Translate every shader listed in ../shaders/index.tsv into sgl_shaders.c
cd "$(dirname "$0")"
files=$(awk -F'\t' 'NR>1 {print "../shaders/"$4}' ../shaders/index.tsv)
python3 glsl2c.py sgl_shaders.c $files

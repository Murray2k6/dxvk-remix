"""Writes a SPIR-V file as numbers for an array in C. usage: words.py IN.spv OUT.inc"""
import array
import sys

words = array.array('I', open(sys.argv[1], 'rb').read())
open(sys.argv[2], 'w').write(','.join(map(str, words)))

"""The modules that generate the seeds of the fuzz targets, one named after each
target, and the code that they share. tests/fuzz/make_seeds.py runs them.

This file makes the folder a regular package, which Python prefers to a
namespace package, so that no other module named seeds can replace it.
"""

"""The modules that make the fuzz targets' seeds, which tests/fuzz/make_seeds.py runs: one for each target, named
after it, and the code that they share. A package of its own, not a namespace package, so that no other module
named seeds can take its place."""

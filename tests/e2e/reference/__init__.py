"""The second implementations that the end-to-end tests compare the firmware's code with, one module for each piece.

Each module works a thing out again in Python, by another method, with none
of the firmware's code. The test of a piece compares the two on files that
the test makes, tools/check-books.py compares them on real books, and the
seeds of some fuzz targets come from them.

The modules import `support` from the folder above. So a script that imports
one has that folder on its path, and it sets sys.dont_write_bytecode first, or
Python leaves compiled copies of the modules beside them.
"""

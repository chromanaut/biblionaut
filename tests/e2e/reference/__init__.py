"""Second implementations that the end-to-end tests compare the firmware's code
with, one module for each piece.

Each module computes a piece's result in Python, by another method and with none
of the firmware's code. The test of a piece compares the two on files that the
test makes. tools/check-books.py compares them on real books, and the makers of
some fuzz seeds use the modules too.

The modules import `support` from the folder above, so a script that imports one
must have that folder on its path. The script must also set
sys.dont_write_bytecode first, or Python writes compiled copies of the modules
beside them.
"""

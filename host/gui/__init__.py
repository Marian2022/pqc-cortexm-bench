"""gui - PySide6 front end for the PQC benchmark bench (WP3).

A thin shell over host/pqbench/: the widgets collect a RunPlan and render
OpResults, and never touch serial, west or the PPK2 themselves. Everything the
GUI can do, host/pq_bench.py can do headlessly - which keeps thesis runs
scriptable and the engine testable without Qt.
"""

PYTHON ?= python3

.PHONY: check
check:
	$(PYTHON) tools/check_quality_gates.py
	$(PYTHON) tools/test_watch_protocol_contract.py
	$(PYTHON) -m unittest discover -s server -p 'test_*.py'

#!/usr/bin/env python3
"""Check gathering diagnostics against actual native exit approval criteria."""
from test_native_map_exit_preflight import main

if __name__ == '__main__':
    main('native_exit_gathering_test.cc', 'NATIVE_EXIT_GATHERING')

#!/usr/bin/env python3
"""Check scenery interruption rollback through the native command executor."""

from test_native_map_exit_preflight import main

if __name__ == '__main__':
    main('native_scenery_timer_rollback_test.cc', 'NATIVE_SCENERY_TIMER_ROLLBACK')

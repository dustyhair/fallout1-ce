"""Check independent native save inspection without installed game data."""

import importlib.util
import pathlib
import struct
import unittest


DRIVER_PATH = pathlib.Path(__file__).resolve().parents[1] / 'test_native_multiplayer_roster_save.py'
SPEC = importlib.util.spec_from_file_location('native_roster_save_driver', DRIVER_PATH)
DRIVER = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(DRIVER)


def object_record(native_id, pid, sid=-1, children=(), data=None):
    critter = pid >> 24 == 1
    header = [native_id, 20100 if critter else -1, 0, 0, 0, 0, 0, 2,
              0x01000001 if critter else 1, 0, 0, pid, -1, 0, 0, 0, sid, -1]
    data = data if data is not None else ([0] * 11 if critter else [0])
    result = struct.pack('>18i3i', *header, len(children), len(children), 0)
    result += struct.pack(f'>{len(data)}i', *data)
    return result + b''.join(struct.pack('>i', quantity) + child for quantity, child in children)


class NativeRosterDiskInspectionTest(unittest.TestCase):
    def setUp(self):
        weapon = object_record(101, 4, sid=0x02000001, data=[0, 7, 29])
        medicine = object_record(102, 40)
        self.tree = object_record(100, 0x01000000, children=[(1, weapon), (4, medicine)])

    def test_consumes_native_weapon_and_stack_records(self):
        records = DRIVER.inspect_native_roster_tree(self.tree, set(), set())
        self.assertEqual([record['id'] for record in records], [100, 101, 102])
        self.assertEqual(records[1]['data'], (0, 7, 29))
        self.assertEqual(records[1]['sid'], 0x02000001)
        self.assertEqual(records[2]['quantity'], 4)

    def test_quest_misc_charges_preserve_following_item_alignment(self):
        # Stock chip, repair book, scorpion tail, pump parts and rope are MISC.
        # proto_write_protoUpdateData writes flags AND charges for this type.
        for pid in (55, 76, 92, 98, 127):
            with self.subTest(pid=pid):
                quest = object_record(101, pid, data=[0, -1])
                medicine = object_record(102, 40)
                tree = object_record(100, 0x01000000,
                                     children=[(1, quest), (4, medicine)])
                records = DRIVER.inspect_native_roster_tree(tree, set(), set())
                self.assertEqual(records[1]['data'], (0, -1))
                self.assertEqual((records[2]['pid'], records[2]['quantity']), (40, 4))
                truncated = object_record(100, 0x01000000,
                                          children=[(1, object_record(101, pid))])
                with self.assertRaises(RuntimeError):
                    DRIVER.inspect_native_roster_tree(truncated, set(), set())

    def test_every_truncated_record_and_trailing_byte_rejects(self):
        for length in range(len(self.tree)):
            with self.subTest(length=length), self.assertRaises(RuntimeError):
                DRIVER.inspect_native_roster_tree(self.tree[:length], set(), set())
        with self.assertRaises(RuntimeError):
            DRIVER.inspect_native_roster_tree(self.tree + b'\0', set(), set())

    def test_collisions_include_inventory_and_other_players(self):
        for native_ids, script_ids in [({101}, set()), (set(), {0x02000001})]:
            with self.assertRaises(RuntimeError):
                DRIVER.inspect_native_roster_tree(self.tree, native_ids, script_ids)
        ids, scripts = set(), set()
        DRIVER.inspect_native_roster_tree(self.tree, ids, scripts)
        other = object_record(200, 0x01000000, children=[(1, object_record(102, 40))])
        with self.assertRaises(RuntimeError):
            DRIVER.inspect_native_roster_tree(other, ids, scripts)

    def test_bad_stack_and_unknown_prototype_reject(self):
        for quantity, pid in [(0, 40), (-1, 40), (1, 999)]:
            malformed = object_record(100, 0x01000000,
                                      children=[(quantity, object_record(101, pid))])
            with self.assertRaises(RuntimeError):
                DRIVER.inspect_native_roster_tree(malformed, set(), set())

    def test_item_script_probe_finds_only_matching_native_record(self):
        sid, native_id = 0x03004E20, 20002
        header = struct.pack('>6i', sid, -1, 5, 16, 0, native_id)
        data = b'\0' * 4 + header + b'\0' * 16
        self.assertEqual(DRIVER.find_native_item_script_record(data, sid, native_id), [4])
        self.assertEqual(DRIVER.find_native_item_script_record(data, sid, native_id + 1), [])
        self.assertEqual(DRIVER.find_native_item_script_record(data[:24], sid, native_id), [])
        self.assertEqual(DRIVER.find_native_item_script_record(b'\0' + header, sid, native_id), [])
        self.assertEqual(DRIVER.find_native_item_script_record(header + header, sid, native_id), [0, 24])
        for invalid_sid, invalid_id in [(0x04004E20, native_id), (sid, -1)]:
            with self.assertRaises(RuntimeError):
                DRIVER.find_native_item_script_record(data, invalid_sid, invalid_id)

    def test_nested_container_retains_script_and_owner_depth(self):
        medicine = object_record(302, 40, sid=0x03000001)
        bag = object_record(301, 211, children=[(3, medicine)])
        root = object_record(300, 0x01000000, children=[(1, bag)])
        records = DRIVER.inspect_native_roster_tree(root, set(), set())
        self.assertEqual([record['depth'] for record in records], [0, 1, 2])
        self.assertEqual(records[2]['sid'], 0x03000001)
        self.assertEqual(records[2]['quantity'], 3)


if __name__ == '__main__':
    unittest.main()

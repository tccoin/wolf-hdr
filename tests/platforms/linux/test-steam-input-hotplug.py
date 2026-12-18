#!/usr/bin/env python3
import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('hotplug', ROOT / 'docker/steam-input-hotplug.py')
hotplug = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hotplug)


class HotplugTests(unittest.TestCase):
    def setup_tree(self, directory):
        root = Path(directory)
        sys_input = root / 'sys'
        for owner, event, joystick, minor in [('input77', 'event21', 'js3', 85),
                                              ('input88', 'event22', 'js4', 86)]:
            for name, dev in [(event, f'13:{minor}'), (joystick, f'13:{minor - 82}')]:
                node = sys_input / owner / name
                node.mkdir(parents=True)
                (node / 'dev').write_text(dev)
        messages = []
        publisher = hotplug.Publisher(sys_input, root / 'dev', root / 'udev', messages.append)
        return root, publisher, messages

    def test_exact_ownership_and_cleanup(self):
        with tempfile.TemporaryDirectory() as directory:
            root, publisher, messages = self.setup_tree(directory)
            with patch.object(hotplug.os, 'mknod', side_effect=lambda path, *_: path.touch()), \
                    patch.object(hotplug.os, 'chown'):
                publisher.reconcile({'input77'})
                self.assertTrue((root / 'dev/event21').exists())
                self.assertFalse((root / 'dev/event22').exists()) # other lobby
                self.assertEqual(len(messages), 2)
                publisher.reconcile({'input77'})
                self.assertEqual(len(messages), 2) # idempotent; no repeated adds
                publisher.reconcile(set())
                self.assertFalse((root / 'dev/event21').exists())
                self.assertEqual([m['ACTION'] for m in messages], ['add', 'add', 'remove', 'remove'])
                self.assertFalse((root / 'udev/c13:85').exists())

    def test_reconnect_and_preserve_existing_nodes(self):
        with tempfile.TemporaryDirectory() as directory:
            root, publisher, messages = self.setup_tree(directory)
            (root / 'dev').mkdir()
            (root / 'dev/js3').write_text('external node: preserve')
            with patch.object(hotplug.os, 'mknod', side_effect=lambda path, *_: path.touch()), \
                    patch.object(hotplug.os, 'chown'):
                publisher.reconcile({'input77'})
                publisher.reconcile(set())
                self.assertEqual((root / 'dev/js3').read_text(), 'external node: preserve')
                publisher.reconcile({'input88'})
                self.assertTrue((root / 'dev/event22').exists())
                self.assertFalse((root / 'dev/event21').exists())

    def test_no_non_gamepads_or_path_traversal(self):
        with tempfile.TemporaryDirectory() as directory:
            root, publisher, messages = self.setup_tree(directory)
            keyboard = root / 'sys/input99/event99'
            keyboard.mkdir(parents=True)
            (keyboard / 'dev').write_text('13:99')
            publisher.reconcile({'../input77', 'input99'})
            self.assertEqual(messages, [])
            self.assertFalse((root / 'dev').exists())

    def test_repairs_missing_node_and_retries_failed_notification(self):
        with tempfile.TemporaryDirectory() as directory:
            root, publisher, messages = self.setup_tree(directory)
            with patch.object(hotplug.os, 'mknod', side_effect=lambda path, *_: path.touch()), \
                    patch.object(hotplug.os, 'chown'):
                publisher.reconcile({'input77'})
                (root / 'dev/event21').unlink()
                publisher.reconcile({'input77'})
                self.assertTrue((root / 'dev/event21').exists())
                self.assertEqual(len([m for m in messages if m['ACTION'] == 'add']), 3)
                publisher.reconcile(set())
                with patch.object(publisher, 'notify', side_effect=OSError('retry')):
                    with self.assertRaises(OSError):
                        publisher.reconcile({'input77'})
                self.assertFalse((root / 'dev/event21').exists())
                self.assertEqual(publisher.tracked, {})
                publisher.reconcile({'input77'})
                self.assertTrue((root / 'dev/event21').exists())

    def test_proves_ownership_with_pidfd_not_global_vid_pid(self):
        with tempfile.TemporaryDirectory() as directory:
            proc = Path(directory)
            for pid, comm, target in [(1, 'steam', '/dev/uinput'),
                                      (2, 'other', '/dev/uinput'),
                                      (3, 'steam', '/dev/input/event18')]:
                process = proc / str(pid)
                (process / 'fd').mkdir(parents=True)
                (process / 'comm').write_text(comm)
                (process / 'fd/7').symlink_to(target)
            with patch.object(hotplug, 'input_for_fd', return_value='input77') as query:
                self.assertEqual(hotplug.owned_inputs(proc), {'input77'})
                query.assert_called_once_with(1, 7)


if __name__ == '__main__':
    unittest.main()

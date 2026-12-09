#!/usr/bin/env python3
import unittest
from macos_host_preflight import classify_console


class ConsolePreflightTests(unittest.TestCase):
    def active(self):
        return {"IOConsoleLocked": False, "IOConsoleUsers": [
            {"kCGSSessionOnConsoleKey": True, "kCGSessionLoginDoneKey": True}]}

    def test_unlocked_root_ignores_stale_nested_lock_strings(self):
        root = self.active()
        root["Stats"] = {"CGSSessionScreenIsLocked": True}
        root["IORegistryEntryChildren"] = [{"IOConsoleLocked": True}]
        self.assertEqual(classify_console(root)["console"], "unlocked")

    def test_actual_root_lock_blocks(self):
        root = self.active()
        root["IOConsoleLocked"] = True
        self.assertEqual(classify_console(root)["console"], "locked")

    def test_supported_plist_root_shapes(self):
        self.assertEqual(classify_console([self.active()])["console"], "unlocked")
        for data in (None, [], [self.active(), self.active()]):
            self.assertEqual(classify_console(data)["console"], "unknown")

    def test_missing_or_nonboolean_is_unknown_not_locked(self):
        for value in (None, "No", "Yes", 0, 1):
            root = self.active()
            root["IOConsoleLocked"] = value
            self.assertEqual(classify_console(root)["console"], "unknown")

    def test_login_must_be_completed_on_console(self):
        for users in ([], None, [{"kCGSSessionOnConsoleKey": True}],
                      [{"kCGSessionLoginDoneKey": True}]):
            root = self.active()
            root["IOConsoleUsers"] = users
            self.assertEqual(classify_console(root)["console"], "unknown")


if __name__ == "__main__":
    unittest.main()

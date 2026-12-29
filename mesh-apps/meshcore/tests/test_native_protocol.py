"""Exercise the binary companion codec independently of a BLE controller."""
import ctypes
from pathlib import Path
import subprocess
import tempfile
import unittest

APP = Path(__file__).resolve().parents[1]

class Codec(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        lib = Path(cls.tmp.name) / 'codec.so'
        subprocess.run(['cc', '-shared', '-fPIC', '-std=c11', '-Wall', '-Wextra', '-Werror',
                        str(APP / 'native_protocol.c'), '-o', str(lib)], check=True)
        cls.lib = ctypes.CDLL(str(lib))
        cls.lib.mc_message.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_void_p]
        cls.lib.mc_message.restype = ctypes.c_bool
        cls.lib.mc_outgoing.argtypes = [ctypes.c_char_p, ctypes.c_uint32, ctypes.c_void_p]
        cls.lib.mc_outgoing.restype = ctypes.c_uint

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def message(self, data):
        out = ctypes.create_string_buffer(251)
        result = self.lib.mc_message(data, len(data), out)
        return out.value if result else None

    def send(self, line):
        out = ctypes.create_string_buffer(100)
        n = self.lib.mc_outgoing(line, 0x12345678, out)
        return out.raw[:n]

    def test_message_versions_and_truncation(self):
        self.assertEqual(self.message(b'\x08' + bytes(7) + b'hello'), b'C00hello')
        self.assertEqual(self.message(b'\x10' + bytes(3) + bytes.fromhex('11223344abcd') + bytes(6) + b'hello'),
                         b'D11223344ABCDhello')
        self.assertIsNone(self.message(b'\x07' + bytes(7) + b'\x02' + bytes(4)))
        self.assertIsNone(self.message(b'\x11\x00'))

    def test_send_and_reject_malformed(self):
        self.assertEqual(self.send(b'C00hi'), b'\x03\x00\x00\x78\x56\x34\x12hi')
        self.assertEqual(self.send(b'D11223344ABCDhi'), b'\x02\x00\x00\x78\x56\x34\x12' + bytes.fromhex('11223344abcd') + b'hi')
        for line in (b'C0', b'CZZhi', b'C00', b'C00' + b'x' * 61, b'C00\n'):
            self.assertEqual(self.send(line), b'')

if __name__ == '__main__':
    unittest.main()

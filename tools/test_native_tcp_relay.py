#!/usr/bin/env python3
"""Real loopback echo checks for delayed native transport test relay."""

import pathlib
import socket
import socketserver
import struct
import sys
import threading
import time
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from native_tcp_relay import OpaqueTcpRelay


class _Echo(socketserver.BaseRequestHandler):
    def handle(self):
        self.request.settimeout(5)
        # Let the relay fill its small test queues before the echo reader starts.
        time.sleep(0.08)
        try:
            while data := self.request.recv(8192):
                self.request.sendall(data)
            self.request.shutdown(socket.SHUT_WR)
        except (ConnectionError, OSError):
            pass


class _Server(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = False


class NativeTcpRelayTest(unittest.TestCase):
    def setUp(self):
        self.server = _Server(('127.0.0.1', 0), _Echo)
        self.server_thread = threading.Thread(target=self.server.serve_forever, kwargs={'poll_interval': 0.01})
        self.server_thread.start()
        self.relay = OpaqueTcpRelay(self.server.server_address[1], delay_ms=15,
                                    chunk_bytes=1024, gap_ms=0.2, buffer_bytes=16384).start()

    def tearDown(self):
        self.relay.stop()
        self.server.shutdown()
        self.server.server_close()
        self.server_thread.join(timeout=3)
        self.assertFalse(self.server_thread.is_alive())
        metrics = self.relay.metrics()
        self.assertFalse(metrics['thread_alive'])
        self.assertFalse(metrics['worker_failed'])
        self.assertEqual(metrics['open_sockets'], 0)
        self.assertEqual(metrics['buffered_bytes'], 0)
        self.assertEqual(metrics['active_connections'], 0)
        with self.assertRaises(OSError):
            socket.create_connection(('127.0.0.1', self.relay.port), timeout=0.2)

    def exchange(self, payload):
        errors = []
        with socket.create_connection(('127.0.0.1', self.relay.port), timeout=5) as client:
            client.settimeout(10)
            client.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 4096)

            def send():
                try:
                    client.sendall(payload)
                    client.shutdown(socket.SHUT_WR)
                except BaseException as error:
                    errors.append(error)

            writer = threading.Thread(target=send)
            writer.start()
            received = bytearray()
            try:
                while data := client.recv(8192):
                    received.extend(data)
            finally:
                writer.join(timeout=10)
            self.assertFalse(writer.is_alive())
            self.assertEqual(errors, [])
            self.assertEqual(received, payload)

    def test_byte_conservation_delay_fragmentation_backpressure_and_reconnect(self):
        payload = bytes(range(256)) * 4096
        started = time.monotonic()
        self.exchange(payload)
        self.exchange(b'reconnected\x00\xff' * 317)
        self.assertGreaterEqual(time.monotonic() - started, 0.03)
        self.relay.stop()
        metrics = self.relay.metrics()
        expected = 2 * (len(payload) + len(b'reconnected\x00\xff' * 317))
        self.assertEqual(metrics['connections'], 2)
        self.assertEqual(metrics['completed_connections'], 2)
        self.assertEqual(metrics['bytes_received'], expected)
        self.assertEqual(metrics['bytes_sent'], expected)
        self.assertEqual(metrics['canceled_bytes'], 0)
        self.assertEqual(metrics['errors'], 0)
        self.assertGreater(metrics['read_pauses'], 0)
        self.assertLessEqual(metrics['max_direction_buffer'], 16384)
        self.assertLessEqual(metrics['max_total_buffer'], 32768)
        self.assertLessEqual(metrics['max_chunk_bytes'], 1024)
        self.assertGreaterEqual(metrics['min_observed_delay_ms'], 15)
        self.assertGreaterEqual(metrics['min_observed_write_gap_ms'], 0.2)
        self.assertGreater(metrics['write_calls'], len(payload) // 1024)

    def test_stop_closes_live_half_open_connection_and_thread(self):
        with socket.create_connection(('127.0.0.1', self.relay.port), timeout=5) as client:
            client.settimeout(5)
            client.sendall(b'pending opaque TLS-like bytes' * 2048)
            deadline = time.monotonic() + 2
            while self.relay.metrics()['bytes_received'] == 0 and time.monotonic() < deadline:
                time.sleep(0.005)
            self.assertGreater(self.relay.metrics()['bytes_received'], 0)
            self.relay.stop()
            while True:
                try:
                    if not client.recv(8192):
                        break
                except ConnectionResetError:
                    break
        self.assertEqual(self.relay.metrics()['completed_connections'], 1)

    def test_peer_reset_accounts_for_canceled_bytes_without_worker_failure(self):
        client = socket.create_connection(('127.0.0.1', self.relay.port), timeout=5)
        try:
            client.sendall(b'opaque abandoned stream' * 8192)
            deadline = time.monotonic() + 2
            while self.relay.metrics()['bytes_received'] == 0 and time.monotonic() < deadline:
                time.sleep(0.001)
            self.assertGreater(self.relay.metrics()['bytes_received'], 0)
            client.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
        finally:
            client.close()
        deadline = time.monotonic() + 3
        while self.relay.metrics()['active_connections'] and time.monotonic() < deadline:
            time.sleep(0.005)
        self.assertEqual(self.relay.metrics()['active_connections'], 0)
        # A socket reset ends that stream, while the same relay accepts another.
        self.exchange(b'new connection after peer reset')
        self.relay.stop()
        metrics = self.relay.metrics()
        self.assertEqual(sum(metrics['socket_error_counts'].values()), 1)
        self.assertTrue(set(metrics['socket_error_counts']).issubset({
            'read_remote:ECONNRESET', 'write_remote:ECONNRESET', 'write_remote:EPIPE'}))
        self.assertGreater(metrics['canceled_bytes'], 0)
        self.assertEqual(metrics['bytes_received'], metrics['bytes_sent'] + metrics['canceled_bytes'])
        self.assertEqual(metrics['canceled_on_stop_bytes'], 0)
        self.assertEqual(metrics['connections'], 2)


if __name__ == '__main__':
    unittest.main()

#!/usr/bin/env python3
"""Bounded loopback TCP relay for opaque native multiplayer transport tests."""

import collections
import dataclasses
import errno
import selectors
import socket
import threading
import time


@dataclasses.dataclass
class _Lane:
    source: socket.socket
    target: socket.socket
    queue: collections.deque = dataclasses.field(default_factory=collections.deque)
    buffered: int = 0
    eof: bool = False
    shutdown: bool = False
    next_write: float = 0
    last_write: float = 0


class OpaqueTcpRelay:
    """One selector thread, two capped queues per connection, no payload inspection.

    Each received block waits at least delay_ms before its first byte is sent.
    Partial writes remain queued and writes never exceed chunk_bytes. A full
    direction stops reading its source until downstream capacity returns.
    """

    def __init__(self, target_port, *, port=0, delay_ms=50, chunk_bytes=4096,
                 gap_ms=1, buffer_bytes=131072, max_connections=8):
        if not 0 <= delay_ms <= 1000 or not 0 <= gap_ms <= 100:
            raise ValueError('delay/gap outside bounded test limits')
        if not 1 <= chunk_bytes <= 4096 or not chunk_bytes <= buffer_bytes <= 1048576:
            raise ValueError('invalid chunk or per-direction buffer limit')
        if not 1 <= max_connections <= 32 or not 1 <= target_port <= 65535:
            raise ValueError('invalid connection limit or target port')
        self.target_port, self.port = target_port, port
        self.delay, self.gap = delay_ms / 1000, gap_ms / 1000
        self.chunk_bytes, self.buffer_bytes = chunk_bytes, buffer_bytes
        self.max_connections = max_connections
        self._pairs = []
        self._stop = threading.Event()
        self._thread = None
        self._failure = None
        self._total_buffer = 0
        self._metrics = dict(connections=0, completed_connections=0, rejected_connections=0,
                             bytes_received=0, bytes_sent=0, write_calls=0, read_pauses=0,
                             max_direction_buffer=0, max_total_buffer=0, max_chunk_bytes=0,
                             errors=0, min_observed_delay_ms=None, max_observed_delay_ms=0,
                             min_observed_write_gap_ms=None, canceled_bytes=0,
                             canceled_on_stop_bytes=0, socket_error_counts={},
                             last_error_connection=None, last_error_connection_age_ms=None)

    def start(self):
        if self._thread is not None:
            raise RuntimeError('relay instances cannot be restarted')
        self._selector = selectors.DefaultSelector()
        try:
            self._listener = socket.socket()
            self._listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            self._listener.bind(('127.0.0.1', self.port))
            self._listener.listen(self.max_connections)
            self._listener.setblocking(False)
            self.port = self._listener.getsockname()[1]
            self._wake_read, self._wake_write = socket.socketpair()
            self._wake_read.setblocking(False)
            self._selector.register(self._listener, selectors.EVENT_READ, 'accept')
            self._selector.register(self._wake_read, selectors.EVENT_READ, 'wake')
        except BaseException:
            for name in ('_listener', '_wake_read', '_wake_write'):
                sock = getattr(self, name, None)
                if sock is not None:
                    sock.close()
            self._selector.close()
            raise
        self._thread = threading.Thread(target=self._run, name='native-opaque-tcp-relay')
        self._thread.start()
        return self

    def stop(self):
        if self._thread is None:
            return
        self._stop.set()
        if self._thread.is_alive():
            try:
                self._wake_write.send(b'x')
            except OSError:
                pass
        self._thread.join(timeout=3)
        if self._thread.is_alive():
            raise RuntimeError('relay thread did not stop')
        if self._failure is not None:
            raise RuntimeError('relay selector failed') from self._failure

    def metrics(self):
        return dict(self._metrics, configured_delay_ms=self.delay * 1000,
                    configured_gap_ms=self.gap * 1000, configured_chunk_bytes=self.chunk_bytes,
                    direction_buffer_limit=self.buffer_bytes, connection_limit=self.max_connections,
                    active_connections=len(self._pairs), buffered_bytes=self._total_buffer,
                    thread_alive=bool(self._thread and self._thread.is_alive()),
                    worker_failed=self._failure is not None,
                    open_sockets=sum(sock.fileno() >= 0 for sock in
                                     [getattr(self, name, None) for name in ('_listener', '_wake_read', '_wake_write')]
                                     + [sock for pair in self._pairs for sock in pair['sockets']] if sock is not None))

    def _unregister_close(self, sock):
        try:
            self._selector.unregister(sock)
        except KeyError:
            pass
        sock.close()

    def _close_pair(self, pair, *, stopping=False):
        if pair not in self._pairs:
            return
        self._pairs.remove(pair)
        for lane in pair['lanes']:
            self._metrics['canceled_bytes'] += lane.buffered
            if stopping:
                self._metrics['canceled_on_stop_bytes'] += lane.buffered
            self._total_buffer -= lane.buffered
            lane.queue.clear()
            lane.buffered = 0
        for sock in pair['sockets']:
            self._unregister_close(sock)
        self._metrics['completed_connections'] += 1

    def _record_error(self, error, operation, pair=None):
        self._metrics['errors'] += 1
        key = operation + ':' + errno.errorcode.get(error.errno, str(error.errno))
        counts = self._metrics['socket_error_counts']
        counts[key] = counts.get(key, 0) + 1
        if pair is not None:
            self._metrics['last_error_connection'] = pair['ordinal']
            self._metrics['last_error_connection_age_ms'] = (time.monotonic() - pair['opened']) * 1000

    def _accept(self):
        source, _ = self._listener.accept()
        if len(self._pairs) >= self.max_connections:
            source.close()
            self._metrics['rejected_connections'] += 1
            return
        target = socket.socket()
        for sock in (source, target):
            sock.setblocking(False)
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        result = target.connect_ex(('127.0.0.1', self.target_port))
        if result not in (0, errno.EINPROGRESS, errno.EWOULDBLOCK, errno.EALREADY):
            source.close()
            target.close()
            self._record_error(OSError(result, 'loopback target connect failed'), 'connect')
            return
        self._pairs.append(dict(sockets=(source, target), connecting=target if result else None,
                                ordinal=self._metrics['connections'] + 1, opened=time.monotonic(),
                                lanes=(_Lane(source, target), _Lane(target, source))))
        self._metrics['connections'] += 1

    def _interest(self, pair, now):
        for lane in pair['lanes']:
            if lane.eof and not lane.buffered and not lane.shutdown and pair['connecting'] != lane.target:
                lane.target.shutdown(socket.SHUT_WR)
                lane.shutdown = True
        if all(lane.eof and not lane.buffered for lane in pair['lanes']):
            self._close_pair(pair)
            return
        for sock in pair['sockets']:
            events = 0
            if pair['connecting'] == sock:
                events = selectors.EVENT_WRITE
            else:
                for lane in pair['lanes']:
                    if lane.source == sock and not lane.eof and lane.buffered < self.buffer_bytes:
                        events |= selectors.EVENT_READ
                    if lane.target == sock and lane.queue and max(lane.queue[0][0] + self.delay, lane.next_write) <= now:
                        events |= selectors.EVENT_WRITE
            try:
                self._selector.get_key(sock)
                if events:
                    self._selector.modify(sock, events, pair)
                else:
                    self._selector.unregister(sock)
            except KeyError:
                if events:
                    self._selector.register(sock, events, pair)

    def _read(self, lane):
        data = lane.source.recv(min(16384, self.buffer_bytes - lane.buffered))
        if not data:
            lane.eof = True
            return
        lane.queue.append([time.monotonic(), memoryview(data)])
        lane.buffered += len(data)
        self._total_buffer += len(data)
        self._metrics['bytes_received'] += len(data)
        self._metrics['max_direction_buffer'] = max(self._metrics['max_direction_buffer'], lane.buffered)
        self._metrics['max_total_buffer'] = max(self._metrics['max_total_buffer'], self._total_buffer)
        if lane.buffered == self.buffer_bytes:
            self._metrics['read_pauses'] += 1

    def _write(self, lane):
        now = time.monotonic()
        if not lane.queue or max(lane.queue[0][0] + self.delay, lane.next_write) > now:
            return
        received, data = lane.queue[0]
        sent = lane.target.send(data[:self.chunk_bytes])
        if not sent:
            return
        elapsed = (now - received) * 1000
        minimum = self._metrics['min_observed_delay_ms']
        self._metrics['min_observed_delay_ms'] = elapsed if minimum is None else min(minimum, elapsed)
        self._metrics['max_observed_delay_ms'] = max(self._metrics['max_observed_delay_ms'], elapsed)
        self._metrics['bytes_sent'] += sent
        self._metrics['write_calls'] += 1
        self._metrics['max_chunk_bytes'] = max(self._metrics['max_chunk_bytes'], sent)
        if lane.last_write:
            gap = (now - lane.last_write) * 1000
            minimum = self._metrics['min_observed_write_gap_ms']
            self._metrics['min_observed_write_gap_ms'] = gap if minimum is None else min(minimum, gap)
        lane.last_write = now
        lane.next_write = time.monotonic() + self.gap
        lane.buffered -= sent
        self._total_buffer -= sent
        if sent == len(data):
            lane.queue.popleft()
        else:
            lane.queue[0][1] = data[sent:]

    def _run(self):
        try:
            while not self._stop.is_set():
                now = time.monotonic()
                timeout = 0.1
                for pair in list(self._pairs):
                    try:
                        self._interest(pair, now)
                    except OSError as error:
                        self._record_error(error, 'half_close', pair)
                        self._close_pair(pair)
                        continue
                    for lane in pair['lanes']:
                        if lane.queue:
                            due = max(lane.queue[0][0] + self.delay, lane.next_write) - now
                            if due > 0:
                                timeout = min(timeout, due)
                for key, events in self._selector.select(timeout):
                    if key.data == 'wake':
                        self._wake_read.recv(1024)
                    elif key.data == 'accept':
                        self._accept()
                    else:
                        pair = key.data
                        if pair not in self._pairs:
                            continue
                        operation = 'connect'
                        try:
                            if pair['connecting'] == key.fileobj:
                                error = key.fileobj.getsockopt(socket.SOL_SOCKET, socket.SO_ERROR)
                                if error:
                                    raise OSError(error, 'loopback target connect failed')
                                pair['connecting'] = None
                            for lane in pair['lanes']:
                                if events & selectors.EVENT_READ and lane.source == key.fileobj:
                                    operation = 'read_remote' if lane.source == pair['sockets'][0] else 'read_host'
                                    self._read(lane)
                                if events & selectors.EVENT_WRITE and lane.target == key.fileobj:
                                    operation = 'write_remote' if lane.target == pair['sockets'][0] else 'write_host'
                                    self._write(lane)
                        except BlockingIOError:
                            pass
                        except OSError as error:
                            self._record_error(error, operation, pair)
                            self._close_pair(pair)
        except BaseException as error:
            self._failure = error
        finally:
            for pair in list(self._pairs):
                self._close_pair(pair, stopping=True)
            for sock in (self._listener, self._wake_read, self._wake_write):
                self._unregister_close(sock)
            self._selector.close()

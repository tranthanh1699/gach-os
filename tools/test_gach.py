"""Unit test cho tools/gach: COBS, CRC, đóng/mở khung (khớp src/runtime/src/frame_codec.hpp)."""
import importlib.machinery
import importlib.util
import os
import pty
import random
import select
import threading
import time
import unittest
from pathlib import Path

_loader = importlib.machinery.SourceFileLoader("gach", str(Path(__file__).with_name("gach")))
_spec = importlib.util.spec_from_loader("gach", _loader)
gach = importlib.util.module_from_spec(_spec)
_loader.exec_module(gach)


class CodecTest(unittest.TestCase):
    def test_crc_check_value(self):
        self.assertEqual(gach.crc16(b"123456789"), 0x29B1)

    def test_cobs_roundtrip(self):
        rng = random.Random(1)
        samples = [b"", b"\x00", b"\x00\x00", bytes(254 * [0x11]), bytes(255 * [0x11]), bytes(600 * [0x22])]
        samples += [bytes(rng.randrange(3) for _ in range(rng.randrange(600))) for _ in range(300)]
        samples += [bytes(rng.randrange(1, 256) for _ in range(rng.randrange(600))) for _ in range(300)]
        for data in samples:
            encoded = gach.cobs_encode(data)
            self.assertNotIn(0, encoded)
            self.assertEqual(gach.cobs_decode(encoded), data)

    def test_frame_roundtrip(self):
        frame = gach.encode_frame(gach.TYPE_CMD, 7, b"ls apps")
        self.assertEqual(frame[0], 0)
        self.assertEqual(frame[-1], 0)
        self.assertEqual(gach.decode_frame(frame[1:-1]), (gach.TYPE_CMD, 7, b"ls apps"))

    def test_corrupt_frame_rejected(self):
        frame = bytearray(gach.encode_frame(gach.TYPE_CMD, 7, b"info"))
        frame[3] ^= 0x01
        self.assertIsNone(gach.decode_frame(bytes(frame[1:-1])))

    def test_loglevel_command(self):
        self.assertEqual(gach.loglevel_command([]), "loglevel")
        self.assertEqual(gach.loglevel_command(["d"]), "loglevel d")
        self.assertEqual(gach.loglevel_command(["wifi", "verbose"]), "loglevel wifi verbose")
        self.assertIsNone(gach.loglevel_command(["wifi"]))
        self.assertIsNone(gach.loglevel_command(["a", "b", "c"]))

    def test_merge_live_drops_lines_already_in_history(self):
        history = ["I (100) app: open launcher", "I (200) wifi: connected"]
        live = ["I (200) wifi: connected\n", "I (300) time: NTP sync started\n"]
        self.assertEqual(gach.merge_live(history, live), ["I (300) time: NTP sync started\n"])

    def test_local_packages(self):
        here = str(Path(__file__))
        self.assertEqual(gach.local_packages(["install", here]), [here])
        self.assertIsNone(gach.local_packages(["install", "install/x.gapp"]))  # chỉ có trên thẻ -> board xử lý
        self.assertIsNone(gach.local_packages(["install"]))
        self.assertIsNone(gach.local_packages(["list"]))

    def test_fs_command_line(self):
        self.assertEqual(gach.fs_command_line("ls", ["-l", "apps"]), "ls -l apps")
        self.assertEqual(gach.fs_command_line("head", ["-n", "20", "a.txt"]), "head -n 20 a.txt")
        with self.assertRaises(SystemExit):
            gach.fs_command_line("grep", ["two words", "x"])

    def test_split_fs_invocation(self):
        self.assertEqual(gach.split_fs_invocation(["ls", "-l", "/"], "/dev/x"), ("/dev/x", ["ls", "-l", "/"]))
        self.assertEqual(gach.split_fs_invocation(["-p", "/dev/y", "head", "-n", "3", "f"], "/dev/x"),
                         ("/dev/y", ["head", "-n", "3", "f"]))
        self.assertIsNone(gach.split_fs_invocation(["info"], "/dev/x"))

    def test_diag_commands_pass_through(self):
        self.assertEqual(gach.split_fs_invocation(["log", "-l", "e"], "/dev/x"), ("/dev/x", ["log", "-l", "e"]))
        self.assertEqual(gach.split_fs_invocation(["trace", "export", "t.json"], "/dev/x")[1][0], "trace")

    def test_parse_trace_dump(self):
        lines = ["T 1000 3", "S 0 ui|render", "S 1 UI", "R 0.0.1.1.0 64.1.1.1.0", "S 2 input|touch down",
                 "R a.2.0.1.2.-5"]
        strings, records = gach.parse_trace_dump(lines)
        self.assertEqual(strings, {0: "ui|render", 1: "UI", 2: "input|touch down"})
        self.assertEqual([r["ts"] for r in records], [0x1000, 0x1064, 0x106E])
        self.assertEqual(records[2]["value"], -5)
        self.assertEqual(records[1]["phase"], 1)

    def test_trace_to_chrome(self):
        strings, records = gach.parse_trace_dump(["T 0 2", "S 0 ui|render", "S 1 UI", "R 0.0.1.1.0 a.1.1.1.0"])
        out = gach.trace_to_chrome(strings, records)["traceEvents"]
        self.assertEqual([e["ph"] for e in out[:2]], ["B", "E"])
        self.assertEqual(out[1]["ts"], 10)
        self.assertEqual(out[0]["name"], "render")
        names = [e["args"]["name"] for e in out if e["name"] == "thread_name"]
        self.assertEqual(names, ["UI"])

    def test_event_seq(self):
        self.assertEqual(gach.event_seq("seq 42"), 42)
        self.assertIsNone(gach.event_seq("timeout waiting for device"))

    def test_crash_firmware_sha(self):
        lines = ["task       ui", "dump       14368 bytes, firmware f5c39ed90", "decode ..."]
        self.assertEqual(gach.crash_firmware_sha(lines), "f5c39ed90")
        self.assertEqual(gach.crash_firmware_sha(["no crash"]), "")

    def test_rgb565_to_png_pixels(self):
        import struct
        data = struct.pack("<4H", 0xF800, 0x07E0, 0x001F, 0xFFFF)  # 2x2: đỏ, lục, lam, trắng
        png = gach.rgb565_to_png(2, 2, data)
        self.assertEqual(png[:8], b"\x89PNG\r\n\x1a\n")
        self.assertEqual(decode_png_rgb(png), [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 255)])

    def test_rgb565_to_png_fast(self):
        start = time.monotonic()
        gach.rgb565_to_png(1280, 800, bytes(range(256)) * 8000)
        self.assertLess(time.monotonic() - start, 1.0)

    def test_rgb565_to_png_rejects_short_data(self):
        with self.assertRaises(ValueError):
            gach.rgb565_to_png(4, 4, bytes(10))

    def test_raw_log_is_not_a_frame(self):
        self.assertIsNone(gach.decode_frame(b"I (123) main: OS started\r\n"))


def decode_png_rgb(png: bytes) -> list[tuple[int, int, int]]:
    """Giải PNG RGB8 không nén lọc (filter 0) do rgb565_to_png tạo -> danh sách điểm ảnh."""
    import struct
    import zlib
    width, height = struct.unpack(">II", png[16:24])
    pos, idat = 8, b""
    while pos < len(png):
        (length,), kind = struct.unpack(">I", png[pos:pos + 4]), png[pos + 4:pos + 8]
        if kind == b"IDAT":
            idat += png[pos + 8:pos + 8 + length]
        pos += 12 + length
    raw = zlib.decompress(idat)
    stride = 1 + width * 3
    pixels = []
    for y in range(height):
        row = raw[y * stride:(y + 1) * stride]
        assert row[0] == 0
        pixels += [tuple(row[1 + x * 3:4 + x * 3]) for x in range(width)]
    return pixels


class FakeBoard:
    """Board giả trên pty: trả HELLO cho PING, RESP "echo:<lệnh>" cho CMD, phát LOG đều đặn."""

    def __init__(self, mtu: int = 256, log_period: float = 0.05):
        self.master, self.slave = pty.openpty()
        import tty
        tty.setraw(self.slave)
        self.path = os.ttyname(self.slave)
        self.mtu = mtu
        self.received_types: list[int] = []
        self.received: list[tuple[int, int, bytes]] = []
        self.alive = True
        self.lock = threading.Lock()
        threading.Thread(target=self._run, daemon=True).start()
        if log_period:
            threading.Thread(target=self._logger, args=(log_period,), daemon=True).start()

    def _send(self, ftype: int, fid: int, data: bytes = b"") -> None:
        frame = memoryview(gach.encode_frame(ftype, fid, data))
        with self.lock:
            while self.alive and frame:
                _, writable, _ = select.select([], [self.master], [], 0.2)
                if not writable:
                    return                               # Máy tính không đọc: board thật cũng bỏ (ghi có hạn).
                frame = frame[os.write(self.master, frame):]

    def _logger(self, period: float) -> None:
        count = 0
        while self.alive:
            count += 1
            try:
                self._send(gach.TYPE_LOG, 0, f"I ({count}) fake: tick\n".encode())
            except OSError:
                return
            time.sleep(period)

    def handle(self, ftype: int, fid: int, data: bytes) -> None:
        if ftype == gach.TYPE_PING:
            self._send(gach.TYPE_HELLO, fid, f"gach-bridge 2 FAKE mtu={self.mtu}".encode())
        elif ftype == gach.TYPE_CMD:
            time.sleep(0.002)
            self._send(gach.TYPE_RESP, fid, b"\x00echo:" + data)
        elif ftype == gach.TYPE_DATA_IN:
            self._send(gach.TYPE_ACK_OUT, fid, b"\x00")

    def _run(self) -> None:
        buf = b""
        while self.alive:
            try:
                ready, _, _ = select.select([self.master], [], [], 0.1)
                if not ready:
                    continue
                buf += os.read(self.master, 65536)
            except OSError:
                return
            *chunks, buf = buf.split(b"\x00")
            for chunk in chunks:
                frame = gach.decode_frame(chunk) if chunk else None
                if frame is not None:
                    self.received_types.append(frame[0])
                    self.received.append(frame)
                    self.handle(*frame)

    def close(self) -> None:
        self.alive = False                               # Luồng gửi đang chờ thấy ngay và thoát.
        with self.lock:
            os.close(self.master)
            os.close(self.slave)


class ServerTestBase(unittest.TestCase):
    MTU = 256

    def setUp(self):
        self.fake_board = FakeBoard(mtu=self.MTU)
        self.server = gach.Server(lambda: self.fake_board.path, ("127.0.0.1", 0))
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.clients = []

    def tearDown(self):
        for client in self.clients:
            client.close()
        self.server.shutdown()
        if self.fake_board.alive:
            self.fake_board.close()

    def client(self):
        link = gach.Link(gach.TcpPort(self.server.address))
        link.connect()
        self.clients.append(link)
        return link


class ServerTest(ServerTestBase):
    def test_command_through_server(self):
        ok, msg = self.client().command("info")
        self.assertTrue(ok)
        self.assertEqual(msg, "echo:info")

    def test_two_clients_serialized(self):
        results = {}

        def worker(name, link):
            results[name] = [(f"{name}{i}", link.command(f"{name}{i}")) for i in range(20)]

        threads = [threading.Thread(target=worker, args=(n, self.client())) for n in ("a", "b")]
        for t in threads:
            t.start()
        for t in threads:
            t.join(30)
        pairs = results["a"] + results["b"]
        self.assertEqual(len(pairs), 40)
        self.assertTrue(all(ok and msg == f"echo:{cmd}" for cmd, (ok, msg) in pairs))

    def test_log_fanout(self):
        a, b = self.client(), self.client()
        sa, sb = [], []
        a.log_sink = sa.append
        b.log_sink = sb.append
        time.sleep(0.4)
        self.assertTrue(sa and sb)

    def test_lock_released_on_disconnect(self):
        a = self.client()
        a.send(gach.TYPE_HOST_LOCK, 0)
        self.assertIsNotNone(a.wait(lambda f: f[0] == gach.TYPE_HOST_GRANTED, 2.0))
        a.close()
        ok, _ = self.client().command("info", timeout=2.0)
        self.assertTrue(ok)

    def test_host_frames_never_reach_board(self):
        c = self.client()
        c.log_sink = lambda _t: None
        c.command("info")
        self.assertFalse(any(0x10 <= t < 0x20 or t >= 0x90 for t in self.fake_board.received_types))

    def test_device_lost_reported(self):
        c = self.client()
        self.fake_board.close()
        self.assertIsNotNone(c.wait(lambda f: f[0] == gach.TYPE_HOST_ERROR, 3.0))

    def test_video_only_to_subscribers(self):
        watcher, other = self.client(), self.client()
        got, leaked = [], []
        watcher.video_sink = lambda fid, data: got.append((fid, data))
        other.video_sink = lambda fid, data: leaked.append((fid, data))
        watcher.subscribe_video()
        time.sleep(0.2)
        for part in split_video(9, 8, 8, 90, b"jpegdata" * 1000, 4096):
            self.fake_board._send(gach.TYPE_VIDEO, *part)
        time.sleep(0.3)
        assembler = gach.VideoAssembler()
        images = [img for img in (assembler.feed(fid, data) for fid, data in got) if img]
        self.assertEqual(images, [(8, 8, 90, b"jpegdata" * 1000)])
        self.assertEqual(leaked, [])

    def test_slow_client_does_not_block_others(self):
        import socket
        lazy = socket.create_connection(self.server.address)       # đăng ký log + hình rồi không bao giờ đọc
        lazy.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
        lazy.sendall(gach.encode_frame(gach.TYPE_HOST_SUB_LOG, 0) + gach.encode_frame(gach.TYPE_HOST_SUB_VIDEO, 0))
        time.sleep(0.2)
        blob = bytes(range(256)) * 15
        flood = threading.Thread(target=lambda: [self.fake_board._send(gach.TYPE_VIDEO, 1, blob) for _ in range(3000)],
                                 daemon=True)                       # ~11 MB hình dồn vào client không đọc
        flood.start()
        time.sleep(1.0)
        start = time.monotonic()
        ok, msg = self.client().command("info", timeout=5.0)
        self.assertTrue(ok, msg)
        self.assertLess(time.monotonic() - start, 2.0)
        lazy.close()

    def test_last_video_client_gone_stops_mirror(self):
        viewer = self.client()
        viewer.subscribe_video()
        time.sleep(0.2)
        viewer.close()                                              # VD gach mirror bị kill -9
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline and not self._got_cmd(b"mirror stop"):
            time.sleep(0.05)
        self.assertTrue(self._got_cmd(b"mirror stop"))

    def test_mirror_not_stopped_while_another_viewer_remains(self):
        a, b = self.client(), self.client()
        a.subscribe_video()
        b.subscribe_video()
        time.sleep(0.2)
        a.close()
        time.sleep(0.5)
        self.assertFalse(self._got_cmd(b"mirror stop"))

    def _got_cmd(self, line: bytes) -> bool:
        return any(t == gach.TYPE_CMD and d == line for t, _, d in self.fake_board.received)

    def test_hello_cached_by_server(self):
        self.client()
        before = self.fake_board.received_types.count(gach.TYPE_PING)
        hello = self.client().connect()
        self.assertTrue(hello.startswith("gach-bridge"))
        self.assertLessEqual(self.fake_board.received_types.count(gach.TYPE_PING) - before, 1)


class PortSwitchTest(unittest.TestCase):
    def test_server_moves_back_to_usb_when_it_reappears(self):
        uart, usb = FakeBoard(log_period=0), FakeBoard(log_period=0)
        usb.handle_hello = True
        current = {"path": uart.path}
        server = gach.Server(lambda: current["path"], ("127.0.0.1", 0), prefer=lambda: current["path"])
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            link = gach.Link(gach.TcpPort(server.address))
            link.connect()
            self.assertTrue(link.command("on-uart")[0])
            current["path"] = usb.path                              # cổng USB HS cắm lại
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline and not any(f[0] == gach.TYPE_CMD for f in usb.received):
                link.command("probe", timeout=1.0)
                time.sleep(0.2)
            self.assertTrue(any(f[0] == gach.TYPE_CMD for f in usb.received))
            link.close()
        finally:
            server.shutdown()
            uart.close()
            usb.close()


class ProtocolV2Test(ServerTestBase):
    MTU = 4096

    def test_parse_hello_v2(self):
        self.assertEqual(gach.parse_hello("gach-bridge 2 JC8012P4A1C mtu=4096"), (2, "JC8012P4A1C", 4096))

    def test_parse_hello_v1_defaults_mtu(self):
        self.assertEqual(gach.parse_hello("gach-bridge 1 JC8012P4A1C"), (1, "JC8012P4A1C", 256))

    def test_push_chunks_follow_mtu(self):
        import tempfile
        link = self.client()
        self.assertEqual(link.mtu, 4096)
        with tempfile.NamedTemporaryFile() as tmp:
            tmp.write(bytes(10000))
            tmp.flush()
            self.fake_board.handle = self._push_board(self.fake_board.handle)
            ok, _ = link.push(Path(tmp.name), "x.bin")
        sizes = [len(d) for t, _, d in self.fake_board.received if t == gach.TYPE_DATA_IN]
        self.assertTrue(ok)
        self.assertEqual(sizes, [4096, 4096, 1808])

    def _push_board(self, base):
        board = self.fake_board
        state = {"left": 0}

        def handle(ftype, fid, data):
            if ftype == gach.TYPE_CMD and data.startswith(b"push "):
                state["left"] = int(data.split()[2])
                board._send(gach.TYPE_RESP, fid, b"\x00ready")
            elif ftype == gach.TYPE_DATA_IN:
                state["left"] -= len(data)
                board._send(gach.TYPE_ACK_OUT, fid, b"\x00")
                if state["left"] == 0:
                    board._send(gach.TYPE_RESP, fid, b"\x00done")
            else:
                base(ftype, fid, data)
        return handle


class FindPortTest(unittest.TestCase):
    def setUp(self):
        import tempfile
        self.tmp = tempfile.TemporaryDirectory()
        self.sys = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def add_acm(self, name, product):
        dev = self.sys / name / "device"
        (dev.parent).mkdir(parents=True)
        usb = self.sys / f"usb-{name}"
        usb.mkdir()
        (usb / "product").write_text(product + "\n")
        iface = usb / "iface"
        iface.mkdir()
        dev.symlink_to(iface)

    def test_find_port_prefers_gach_product(self):
        self.add_acm("ttyACM0", "USB JTAG/serial debug unit")
        self.add_acm("ttyACM1", "gach-os")
        self.assertEqual(gach.find_port(None, sys_tty=self.sys, env={}), "/dev/ttyACM1")

    def test_find_port_explicit_wins(self):
        self.add_acm("ttyACM1", "gach-os")
        self.assertEqual(gach.find_port("/dev/ttyUSB3", sys_tty=self.sys, env={}), "/dev/ttyUSB3")
        self.assertEqual(gach.find_port(None, sys_tty=self.sys, env={"GACH_PORT": "/dev/x"}), "/dev/x")

    def test_find_port_falls_back_to_uart(self):
        self.add_acm("ttyACM0", "USB JTAG/serial debug unit")
        self.assertEqual(gach.find_port(None, sys_tty=self.sys, env={}), "/dev/ttyUSB0")


def split_video(seq: int, w: int, h: int, rot: int, jpeg: bytes, mtu: int) -> list[tuple[int, bytes]]:
    """Đóng gói một ảnh thành các mảnh VIDEO (id khung, dữ liệu) như bridge_mirror.cpp."""
    import struct
    first = struct.pack("<IHHHI", seq, w, h, rot, len(jpeg))
    take = mtu - len(first)
    parts = [(0, first + jpeg[:take])]
    offset = take
    while offset < len(jpeg):
        head = struct.pack("<II", seq, offset)
        take = mtu - len(head)
        parts.append((1, head + jpeg[offset:offset + take]))
        offset += take
    return parts


class MirrorTest(unittest.TestCase):
    JPEG = bytes(range(256)) * 40

    def test_video_assembler_single_and_multi(self):
        a = gach.VideoAssembler()
        parts = split_video(1, 800, 1280, 90, self.JPEG, 4096)
        self.assertGreater(len(parts), 1)
        out = [a.feed(*p) for p in parts]
        self.assertEqual(out[-1], (800, 1280, 90, self.JPEG))
        self.assertTrue(all(o is None for o in out[:-1]))

    def test_video_assembler_new_seq_drops_partial(self):
        a = gach.VideoAssembler()
        a.feed(*split_video(1, 8, 8, 0, self.JPEG, 4096)[0])
        out = [a.feed(*p) for p in split_video(2, 8, 8, 0, b"xyz", 4096)]
        self.assertEqual(out, [(8, 8, 0, b"xyz")])

    def test_video_assembler_gap_drops_frame(self):
        a = gach.VideoAssembler()
        parts = split_video(3, 8, 8, 0, self.JPEG, 4096)
        self.assertIsNone(a.feed(*parts[0]))
        self.assertIsNone(a.feed(*parts[2]))
        self.assertTrue(a.need_key)
        self.assertTrue(all(a.feed(*p) is None for p in parts[3:]))

    def test_video_assembler_lost_first_part_ignored(self):
        a = gach.VideoAssembler()
        parts = split_video(4, 8, 8, 0, self.JPEG, 4096)
        self.assertTrue(all(a.feed(*p) is None for p in parts[1:]))

    def test_video_backpressure_drops_old(self):
        f = gach.LatestFrame()
        f.put(b"a")
        f.put(b"b")
        self.assertEqual(f.get(timeout=0.1), b"b")
        self.assertIsNone(f.get(timeout=0.05))

    def test_input_mapping(self):
        self.assertEqual(gach.mirror_input_line("down 10 20"), "input down 10 20")
        self.assertEqual(gach.mirror_input_line("move 1279 799"), "input move 1279 799")
        self.assertEqual(gach.mirror_input_line("up 5 6"), "input up 5 6")
        self.assertEqual(gach.mirror_input_line("back"), "back")
        self.assertEqual(gach.mirror_input_line("home"), "home")
        self.assertEqual(gach.mirror_input_line("key"), "mirror key")
        self.assertIsNone(gach.mirror_input_line("rm -r /"))
        self.assertIsNone(gach.mirror_input_line("down 1 2; reboot"))
        self.assertIsNone(gach.mirror_input_line("down x y"))


class ShellMirrorTest(unittest.TestCase):
    def run_shell(self, lines):
        import builtins
        calls, sent = [], []
        feed = iter(lines)
        orig_input, orig_mirror = builtins.input, gach.do_mirror
        builtins.input = lambda _prompt="": next(feed)
        gach.do_mirror = lambda link, fps, quality, port, browser: calls.append((fps, quality, browser)) or 0

        class FakeLink:
            video_sink = "left over"
            def command(self, line, on_text=print, timeout=0):
                sent.append(line)
                return True, ""
        try:
            link = FakeLink()
            gach.do_shell(link)
        finally:
            builtins.input, gach.do_mirror = orig_input, orig_mirror
        return calls, sent, link

    def test_shell_mirror_runs_pc_viewer(self):
        calls, sent, link = self.run_shell(["mirror", "exit"])
        self.assertEqual(calls, [(30, 80, True)])
        self.assertEqual(sent, [])                  # không gửi "mirror" thô xuống board
        self.assertIsNone(link.video_sink)          # thoát mirror: shell không còn nhận hình

    def test_shell_mirror_with_fps_quality(self):
        calls, _, _ = self.run_shell(["mirror 60 90", "exit"])
        self.assertEqual(calls, [(60, 90, True)])

    def test_shell_mirror_start_opens_viewer(self):
        calls, sent, _ = self.run_shell(["mirror start", "mirror start 45 70", "exit"])
        self.assertEqual(calls, [(30, 80, True), (45, 70, True)])
        self.assertEqual(sent, [])

    def test_shell_board_mirror_subcommands_pass_through(self):
        calls, sent, _ = self.run_shell(["mirror stat", "exit"])
        self.assertEqual(calls, [])
        self.assertEqual(sent, ["mirror stat"])


class FastCodecTest(unittest.TestCase):
    def test_codec_fast_enough_for_video(self):
        data = bytes(range(256)) * 16  # 4 KiB
        start = time.monotonic()
        for _ in range(500):  # ~2 MB
            assert gach.decode_frame(gach.encode_frame(gach.TYPE_DATA_OUT, 1, data)[1:-1])[2] == data
        self.assertLess(time.monotonic() - start, 1.0)


if __name__ == "__main__":
    unittest.main()

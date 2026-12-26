"""Check launch preferences without starting the game or requiring arcade data."""
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch
import play


def test_profiles(root):
    base = root / 'system256'
    base.mkdir()
    for name in ('mc0', 'rom0'):
        (root / name).mkdir()
    (root / 'TC4LOAD-with-firmware.elf').touch()
    (base / 'vpn3-guest.dll').touch()
    prefs = base / 'link-controls.ini'
    with patch.object(play, 'ROOT', root), patch.object(play, 'prepare_cache', return_value=base):
        for side, local, profile in [(1, False, base/'local-play'), (1, True, None),
                                     (2, True, None), (1, False, None), (2, False, None)]:
            play.save_choices(prefs, {'game_language': 'en'})
            def launch():
                return play.profile(side, local, '' if profile else 'test', '', home=profile)
            with patch.object(play, "UPDATE_NOTICE", "../.tc4-update-probe"):
                home, env = launch()
            if local and side == 2:
                assert env["VPN3_VOLUME_MASTER"] == "100"
            assert Path(env["VPN3_ARCADE_SRAM"]) == home / 'tc4-backup.bin'
            backup = Path(env["VPN3_ARCADE_SRAM"])
            if not backup.exists():
                backup.write_bytes(bytes([side]) * 32768)
            launch()
            assert backup.read_bytes() == bytes([side]) * 32768
            assert ("TC4_UPDATE_NOTICE" in env) == (not local or side == 1)
            if "TC4_UPDATE_NOTICE" in env:
                assert (home / env["TC4_UPDATE_NOTICE"]).resolve() == base / ".tc4-update-probe"
            assert (env['VPN3_VSYNC'], env['VPN3_AA'], env['VPN3_AF']) == ('1', 'fxaa', '16')
            assert env['TC4_GAME_LANGUAGE'] == 'en'
            assert env['VPN3_HD_UI'] == '0'
            assert env.get('VPN3_DUMP_HUD', '0') == '0'
            assert env['VPN3_WINDOW_MODE'] == '0'
            play.save_choices(prefs, {'game_language': 'ja'})
            settings = home / play.SETTINGS
            saved = settings.read_bytes()
            assert env["VPN3_BLOOM"] == "0"
            for value, expected in (("1", "1"), ("2", "2"), ("0", "0"), ("3", "0"), ("-1", "0"), ("bad", "0")):
                play.save_choices(settings, {"bloom": value})
                _, again = launch()
                assert again["VPN3_BLOOM"] == expected
            settings.write_bytes(saved)
            play.save_choices(settings, {'vsync': '0', 'af': '4', 'aa': '0', 'hd_ui': '1', 'dump_hud': '1', 'dump_all_hud': '1'})
            before = settings.read_bytes()
            _, env = launch()
            assert 'TC4_UPDATE_NOTICE' not in env
            assert env['TC4_GAME_LANGUAGE'] == 'ja'
            assert (env['VPN3_VSYNC'], env['VPN3_AA'], env['VPN3_AF']) == ('0', 'off', '4')
            assert env['VPN3_HD_UI'] == '1'
            assert env['VPN3_DUMP_HUD'] == env['VPN3_DUMP_ALL_HUD'] == '1'
            assert settings.read_bytes() == before
            play.apply_display(home, env, {"resolution": "6x"})
            for value, expected in [("0", "0"), ("35", "35"), ("100", "100"), ("101", "0"), ("-1", "0")]:
                play.save_choices(settings, {"sharpness": value})
                _, again = launch()
                assert again["VPN3_RESOLUTION"] == "6x"
                assert again.get("VPN3_SHARPNESS", "0") == expected
            play.apply_display(home, env, {"resolution": "performance"})
            _, again = launch()
            assert again["VPN3_RESOLUTION"] == "original" and again["VPN3_SHARPNESS"] == "0"
            settings.write_bytes(saved)
        local=base / "local-play"
        for value in ("0","1"):
            opts={}
            play.apply_display(local,opts,{"cabinet_outputs":value})
            assert opts["VPN3_CABINET_OUTPUTS"]==value
            play.save_choices(local/play.SETTINGS,{"pedal_hide":value})
            _, again=play.profile(1,False,"","r",home=local)
            assert again["VPN3_PEDAL_HIDE"]==value and again["VPN3_CABINET_OUTPUTS"]==value
        print("PASS: pedal direction and cabinet outputs persist")
        for hidden in ("1", "0"):
            play.save_choices(base / "link-controls.ini", {"hide_aim": hidden, "low_latency": hidden})
            for side, linked, key, folder in [(1, False, "", "local-play"), (1, True, "pair", "link-local-1"),
                                               (2, True, "pair", "link-local-2"), (2, False, "lan", "link-lan-2")]:
                profile = base / folder
                profile.mkdir(exist_ok=True)
                play.save_choices(profile / play.SETTINGS, {"sight": "blue-circle"})
                _, env = play.profile(side, linked, key, "r", home=profile)
                assert ("TC4_HIDE_AIM" in env) == (hidden == "1")
                assert ("TC4_LOW_LATENCY" in env) == (hidden == "1")
                assert env["VPN3_SIGHT"] == "blue-circle"
        print("PASS: hide aim overrides both seats without changing styles")
        for window_mode in ('0', '1', '2'):
            home = base / 'local-play'
            env = {}
            play.apply_display(home, env, {"window_mode": window_mode})
            assert env["VPN3_WINDOW_MODE"] == window_mode
            play.save_choices(home / play.SETTINGS, {"sight": "off", "p2_sight": "off"})
            _, env = play.profile(1, False, '', 'r', home=home)
            assert env["VPN3_WINDOW_MODE"] == window_mode
            assert env["VPN3_SIGHT"] == env["VPN3_P2_SIGHT"] == "off"
        play.save_choices(home / play.SETTINGS, {"window_mode": "99"})
        _, env = play.profile(1, False, '', '', home=home)
        assert env["VPN3_WINDOW_MODE"] == "0"
        for side, gain in [(1, '50'), (2, '200')]:
            path = base / f'link-local-{side}' / play.SETTINGS
            play.save_choices(path, {'sensitivity': gain, 'border': '0', 'cabinet_outputs': '1',
                                     'next_weapon': '-3', 'keys_next_weapon': '81', 'p2_next_weapon': '8'})
            _, env = play.profile(side, True, 'test', 's')
            assert env['TC4_LINK_INPUT'] == 's' and env['VPN3_SINDEN_BORDER'] == '0'
            assert env['VPN3_CABINET_OUTPUTS'] == '1' and env['VPN3_SENSITIVITY'] == gain
            assert env['VPN3_BIND_NEXT_WEAPON'] == '-3' and env['VPN3_KEYS_NEXT_WEAPON'] == '81'
            assert env['VPN3_P2_NEXT_WEAPON'] == '8'
            play.save_choices(path, {'sensitivity': '301', 'cabinet_outputs': '2'})
            _, env = play.profile(side, True, 'test', 'r')
            assert 'VPN3_SENSITIVITY' not in env and 'VPN3_CABINET_OUTPUTS' not in env
        print('PASS: independent mouse gains, Sinden layout, cabinet outputs and optional bindings')
        first = base / "link-local-1" / play.SETTINGS
        first.write_text("keys_shoot=345\nkeys_coin=54\nkeys_reload=344\nkeys_start=50\n")
        _, env = play.profile(1, True, "test", "K")
        assert "VPN3_KEYS_SHOOT" not in env and "VPN3_KEYS_COIN" not in env
        play.save_choices(first, {"keys_shoot": "74", "keys_aim_left": "65"})
        _, env = play.profile(1, True, "test", "K")
        assert env["VPN3_KEYS_SHOOT"] == "74" and env["VPN3_KEYS_AIM_LEFT"] == "65"
        test_crosshairs(base, prefs)
        # Solo and co-op read the same keyboard map without linking Solo to another player.
        import launcher
        assert [code for _, code in launcher.SOLO_CONTROLS] == ["a", "1", "r", "d", "K"]
        home = base / "local-play"
        play.save_choices(home / play.SETTINGS, {"keys_shoot": "74", "keys_aim_left": "65", "shoot": "-1"})
        for _, code in launcher.SOLO_CONTROLS:
            _, solo = play.profile(1, False, "", code, home=home)
            assert solo.get("TC4_LINK_INPUT", "a") == code
            assert not {"TC4_LINK_LOCAL", "TC4_LINK_SIDE", "TC4_LINK_ID", "TC4_SPLIT_SCREEN"} & solo.keys()
            assert solo["TC4_LOCAL_BINDINGS"] == env["TC4_LOCAL_BINDINGS"]
            assert solo["VPN3_KEYS_SHOOT"] == "74" and solo["VPN3_BIND_SHOOT"] == "-1"
        print("PASS: Solo keyboard and saved mouse bindings, shared P1 profile, no Link session")
        image = base / "Cabinet = \u00c5.JPG"
        image.touch()
        play.save_choices(prefs, {"bezel_image": str(image)})
        for split in ("fit", "fill", "off", "invalid"):
            play.save_choices(prefs, {"split_screen": split})
            for side in (1, 2):
                _, env = play.profile(side, True, "test", "K")
                assert env["TC4_LINK_INPUT"] == "K"
                assert env.get("TC4_SPLIT_SCREEN") == (split if split in ("fit", "fill") else None)
                assert env.get("TC4_BEZEL") == (str(image) if split == "fit" else None)
                _, env = play.profile(side, False, "test", "r")
                assert "TC4_SPLIT_SCREEN" not in env and "TC4_BEZEL" not in env
            _, env = play.profile(1, False, "", "", home=base/"local-play")
            assert "TC4_SPLIT_SCREEN" not in env and "TC4_BEZEL" not in env
        play.save_choices(prefs, {"split_screen":"fill","full_raster":"1","s_axes_1":"1","s_axes_2":"4"})
        for side, flags in ((1,"1"), (2,"4")):
            home, env = play.profile(side, True, "test", "s")
            assert env["TC4_GUN_AXES"] == flags and env["TC4_FULL_RASTER"] == "1"
            play.apply_display(home, env, {"border":"50"})
            assert env["VPN3_SINDEN_BORDER"] == "50"
            _, env = play.profile(side, True, "test", "r")
            assert env["TC4_GUN_AXES"] == "0" and env["VPN3_SINDEN_BORDER"] == "50"
            _, env = play.profile(side, False, "test", "r")
            assert "TC4_GUN_AXES" not in env and "TC4_FULL_RASTER" not in env
        print("PASS: independent axes, thin border, local raster preference")
        image.unlink()
        for value in (str(image), str(prefs), "relative.png", ""):
            play.save_choices(prefs, {"split_screen": "fit", "bezel_image": value})
            assert "TC4_BEZEL" not in play.profile(1, True, "test", "K")[1]
        print("PASS: optional local Fit background, both players, missing and unsupported files")
        for width, height in ((640,480), (1365,767), (1920,1080), (3840,2160)):
            left, right = play.split_rects(width, height)
            assert left == (0, 0, width//2, height)
            assert right == (left[2], 0, width-left[2], height)
        print("PASS: exact split extents, shared keyboard and local-only split preferences")
        bad = dict(game_language='xx', free_play='true', lives='0', difficulty='9')
        assert play.arcade_choices(bad) == dict(game_language='en', free_play='0', lives='3', difficulty='2')
        for lives, level in [('1', '0'), ('7', '3'), ('9', '4')]:
            play.save_choices(prefs, dict(game_language='es', free_play='1', lives=lives, difficulty=level))
            for side, local, session, home in [(1, False, '', base/'local-play'), (1, True, 'test', None),
                                                (2, True, 'test', None), (1, False, 'test', None),
                                                (2, False, 'test', None)]:
                _, env = play.profile(side, local, session, '', home=home)
                assert env['TC4_GAME_LANGUAGE'] == 'es' and env['TC4_FREE_PLAY'] == '1'
                assert env['TC4_LIVES'] == lives and env['TC4_DIFFICULTY'] == level
                assert 'TC4_OPERATOR_TEST' not in env
        print("PASS: arcade preferences and Spanish for Solo, local and LAN, invalid defaults")
        prefs.unlink()
        (base / 'local-play' / play.SETTINGS).write_text('resolution=4k\n')
        _, env = play.profile(1, False, '', '', home=base/'local-play')
        assert env['TC4_GAME_LANGUAGE'] == 'en'
        assert (env['VPN3_VSYNC'], env['VPN3_AA'], env['VPN3_AF']) == ('1', 'fxaa', '16')
        assert env['VPN3_RESOLUTION'] == '4k'


        p2 = base / "link-local-2" / play.SETTINGS
        for saved, accept, expected in (("0", True, "100"), ("0", False, "0"), ("57", True, "57")):
            play.save_choices(prefs, {"local_p2_audio_checked": "0"})
            play.save_choices(p2, {"master": saved, "music": "31"})
            calls = []
            play.review_local_audio(prefs, lambda: calls.append(1) or accept)
            assert len(calls) == int(saved == "0")
            _, env = play.profile(2, True, "test", "r")
            assert env["VPN3_VOLUME_MASTER"] == expected and env["VPN3_VOLUME_MUSIC"] == "31"
            play.save_choices(p2, {"master": "0"})
            play.review_local_audio(prefs, lambda: calls.append(2) or True)
            assert play.read_settings(p2)["master"] == "0" and 2 not in calls
        print("PASS: new P2 audio, legacy mute opt-in, opt-out and saved mixer levels")


def test_crosshairs(base, prefs):
    import os
    import struct
    import zlib

    def png(width, height):
        def chunk(tag, data):
            return (struct.pack(">I", len(data)) + tag + data +
                    struct.pack(">I", zlib.crc32(tag + data)))
        header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
        pixels = zlib.compress(bytes((width * 4 + 1) * height))
        return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", pixels) + chunk(b"IEND", b"")

    first, second = base / "P1 = \u00c5.PNG", base / "P2.png"
    first.write_bytes(png(512, 512))
    second.write_bytes(png(1, 1))
    main, peer = "VPN3_CUSTOM_CROSSHAIR", "VPN3_P2_CUSTOM_CROSSHAIR"
    solo = base / "local-play"
    saved, settings = prefs.read_bytes(), (solo / play.SETTINGS).read_bytes()
    with patch.dict(os.environ, {main: str(first), peer: str(second)}):
        _, env = play.profile(1, False, "", "", home=solo)
        assert main not in env and peer not in env
        play.save_choices(prefs, {"crosshair_p1": str(first), "crosshair_p2": str(second), "hide_aim": "1"})
        for local, session, side in [(False, "", 1), (True, "pair", 1), (True, "pair", 2),
                                     (False, "lan", 1), (False, "lan", 2)]:
            _, env = play.profile(side, local, session, "r", home=None if session else solo)
            expected = (first, second) if side == 1 else (second, first)
            assert (env[main], env[peer]) == tuple(map(str, expected))
            assert env["TC4_HIDE_AIM"] == "1"
        play.save_choices(solo / play.SETTINGS, {"sight": "off", "p2_sight": "custom"})
        play.save_choices(prefs, {"crosshair_p1": "", "hide_aim": "0", "solo_side": "2"})
        _, env = play.profile(1, False, "", "", home=solo)
        assert main not in env and env[peer] == str(second) and "TC4_HIDE_AIM" not in env
        assert env["VPN3_SIGHT"] == "off" and env["VPN3_P2_SIGHT"] == "custom"
        for invalid in (b"bad", png(513, 1), png(1, 513), png(0, 1), png(1, 0)):
            second.write_bytes(invalid)
            assert play.crosshair_png(str(second)) is None
        second.unlink()
        _, env = play.profile(2, True, "pair", "r")
        assert main not in env and peer not in env
    prefs.write_bytes(saved)
    (solo / play.SETTINGS).write_bytes(settings)
    print("PASS: PNG limits, independent seats, linked P2 routing, hidden and missing sights")


def test_reports(root):
    from types import SimpleNamespace
    home = root / "system256"
    home.mkdir()
    game = SimpleNamespace(pid=100, returncode=None)
    jobs = [(home, {"TC4_LINK_ID": "PRIVATE", "VPN3_RESOLUTION": "4k", "VPN3_AA": "PRIVATE"})]
    (home / "link.log").write_text(
        "PRIVATE /Users/test\n[GS] D3D11: Adapter: NVIDIA GeForce RTX 4070 Ti\n"
        "[TC4 GS perf] frame=4500 idle_ms=41.72 queue_wait_ms=8.33 ring_wait_ms=0.00\n"
        "[perf] vsync=4500 guest_vps=60.0 host_fps=59.9 black_frames=0 "
        "last_black(tick=0 dispfbp=0x0 srcfbp=0x0) audio_rate=48000 audio_underruns=+2 audio_dropped_frames=+1\n"
        "host=192.168.10.1 PRIVATE\n")
    with patch.object(play, "ROOT", root), patch.object(play, "windows", return_value=[1]), \
            patch.object(play, "_usage", return_value="RAM 300 MiB"), \
            patch.object(play, "user") as user:
        report = play.SessionReport("join", 0)
        start = report.started
        user.IsHungAppWindow.return_value = True
        assert not report.sample([game], jobs, start)
        user.IsHungAppWindow.return_value = False
        assert not report.sample([game], jobs, start+9)
        user.IsHungAppWindow.return_value = True
        for elapsed in (12, 15, 18, 21):
            assert not report.sample([game], jobs, start+elapsed)
        assert report.sample([game], jobs, start+24)
        assert not report.sample([game], jobs, start+27)
        text, saved = report.last
        assert "P2" in text and "59.9 fps" in text and "4070 Ti" in text and "RAM 300" in text
        assert "queue wait 8.33" in text and "LOW_LATENCY=0" in text
        assert "PRIVATE" not in text and "192.168" not in text and "Users" not in text
        assert (home/"reports"/saved).read_text(encoding="utf-8").strip() == text
        game.returncode = -1073741819
        with patch.object(play.Path, "mkdir", side_effect=OSError):
            report.snapshot([game], jobs, "Unexpected game exit")
        assert "0xC0000005" in report.last[0] and report.last[1] is None
        print("PASS: transient vs sustained hang, exit code, privacy and clipboard fallback")


def test_loader(home):
    log = home / "link.log"
    assert not play.guest_diagnostic(home, 2)
    for code in (4551, 577, 1260):
        log.write_text(f"Could not load the locally compiled guest (Win32 {code}).\nPRIVATE")
        message = play.guest_diagnostic(home, 2)
        assert "3077" in message and "PRIVATE" not in message and "Smart App Control" in message
        assert not play.guest_diagnostic(home, 0)
    assert "3077" in play.guest_diagnostic(home, 0xc0e90002 - (1 << 32))
    log.write_text("Could not load the locally compiled guest (Win32 126).")
    assert "3077" not in play.guest_diagnostic(home, 2)
    log.write_text("unrelated failure")
    assert not play.guest_diagnostic(home, 2)
    print("PASS: policy, signature, missing dependency and unrelated exit diagnostics")


if __name__ == '__main__':
    with TemporaryDirectory() as temp:
        test_loader(Path(temp))
    with TemporaryDirectory() as temp:
        test_reports(Path(temp))
    with TemporaryDirectory() as temp:
        test_profiles(Path(temp))
    print('PASS: Solo, Local P1/P2, LAN P1/P2, saved choices and legacy profiles')

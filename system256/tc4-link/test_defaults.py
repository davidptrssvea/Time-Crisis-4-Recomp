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
            assert ("TC4_UPDATE_NOTICE" in env) == (not local or side == 1)
            if "TC4_UPDATE_NOTICE" in env:
                assert (home / env["TC4_UPDATE_NOTICE"]).resolve() == base / ".tc4-update-probe"
            assert (env['VPN3_VSYNC'], env['VPN3_AA'], env['VPN3_AF']) == ('1', 'fxaa', '16')
            assert env['TC4_GAME_LANGUAGE'] == 'en'
            play.save_choices(prefs, {'game_language': 'ja'})
            settings = home / play.SETTINGS
            saved = settings.read_bytes()
            play.save_choices(settings, {'vsync': '0', 'af': '4', 'aa': '0'})
            before = settings.read_bytes()
            _, env = launch()
            assert 'TC4_UPDATE_NOTICE' not in env
            assert env['TC4_GAME_LANGUAGE'] == 'ja'
            assert (env['VPN3_VSYNC'], env['VPN3_AA'], env['VPN3_AF']) == ('0', 'off', '4')
            assert settings.read_bytes() == before
            settings.write_bytes(saved)
        prefs.unlink()
        (base / 'local-play' / play.SETTINGS).write_text('resolution=4k\n')
        _, env = play.profile(1, False, '', '', home=base/'local-play')
        assert env['TC4_GAME_LANGUAGE'] == 'en'
        assert (env['VPN3_VSYNC'], env['VPN3_AA'], env['VPN3_AF']) == ('1', 'fxaa', '16')
        assert env['VPN3_RESOLUTION'] == '4k'


if __name__ == '__main__':
    with TemporaryDirectory() as temp:
        test_profiles(Path(temp))
    print('PASS: Solo, Local P1/P2, LAN P1/P2, saved choices and legacy profiles')

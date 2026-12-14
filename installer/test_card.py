"""Run with the path to your own A49 card. All mutation tests use memory only."""
import json
from pathlib import Path
import sys
import prepare
from unittest.mock import patch


def test(path):
    card, game = prepare.select_card([path])
    manifest = json.loads((prepare.BASE / 'files.json').read_text())
    assert prepare.sha(game) == prepare.GAME_HASH
    original = path.read_bytes()
    assert prepare.check_card(card, manifest, original)[0]
    # Only the individually verified card variants allow changes outside
    # installed files. Catalog matches must keep the catalogued bytes.
    parts = b''.join(card[o:o+n] for _, o, n in prepare.CARD_VARIANTS)
    known = prepare.sha(parts) in prepare.CARD_HASHES
    if known:
        for data in (card, card + bytes(262144),
                     b''.join(card[i:i+512] + bytes(16) for i in range(0, len(card), 512))):
            assert any(prepare.check_card(sample, manifest)[0] for sample in prepare.card_images(data))
    changed = bytearray(card)
    changed[-512] ^= 1
    assert bool(prepare.check_card(changed, manifest)[0]) == known
    changed[-512] ^= 1
    for offset in (277504, 44032, 274432, 276480, 5624560, 5655696, 5181440):
        changed[offset] ^= 1
        assert prepare.check_card(changed, manifest)[0] is None
        changed[offset] ^= 1
    assert not list(prepare.card_images(card[:-1]))
    # Exercise both catalog layouts with synthetic identities, without
    # embedding any card data. No change to production catalog constants.
    other = bytearray(card)
    other[276480] ^= 0x80
    other = bytes(other)
    full = b''.join(other[i:i+512] + bytes(16) for i in range(0, len(other), 512))
    with patch.object(prepare, "MAME_MAIN", prepare.catalog_id(other)):
        for image in (other, full, other + bytes(262144)):
            assert any(prepare.check_card(sample, manifest, image)[0]
                       for sample in prepare.card_images(image))
        assert not prepare.check_card(other[:-1] + bytes([other[-1] ^ 1]), manifest)[0]
    with patch.object(prepare, "MAME_FULL", prepare.catalog_id(full)):
        assert prepare.check_card(other, manifest, full)[0]
        assert not prepare.check_card(other, manifest, full[:-1]+b"X")[0]
        assert not prepare.check_card(other, manifest)[0]
    bad = bytearray(other)
    bad[277504] ^= 1
    with patch.object(prepare, "MAME_MAIN", prepare.catalog_id(bad)):
        assert prepare.check_card(bad, manifest)[1] == "TC4LOAD program or card layout"
    print("PASS: synthetic World/Japan catalog paths and altered contents")
    print("PASS: A49 layout, unused data, program, boot, region and module integrity")


if __name__ == "__main__":
    test(Path(sys.argv[1]))

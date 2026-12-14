"""Run with the path to your own A49 card. All mutation tests use memory only."""
import json
from pathlib import Path
import sys
import prepare


def test(path):
    card, game = prepare.select_card([path])
    manifest = json.loads((prepare.BASE / 'files.json').read_text())
    assert prepare.sha(game) == prepare.GAME_HASH
    for data in (card, card + bytes(262144),
                 b''.join(card[i:i+512] + bytes(16) for i in range(0, len(card), 512))):
        assert any(prepare.check_card(sample, manifest)[0] for sample in prepare.card_images(data))
    changed = bytearray(card)
    changed[-512] ^= 1
    assert prepare.check_card(changed, manifest)[0]
    for offset in (277504, 44032, 274432, 5624560, 5655696, 5181440):
        changed[offset] ^= 1
        assert prepare.check_card(changed, manifest)[0] is None
        changed[offset] ^= 1
    assert not list(prepare.card_images(card[:-1]))
    print("PASS: A49 layout, unused data, program, boot, region and module integrity")


if __name__ == "__main__":
    test(Path(sys.argv[1]))

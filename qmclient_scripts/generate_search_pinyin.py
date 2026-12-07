"""从 Unicode 17.0.0 的 Unihan.zip 生成设置搜索使用的普通话读音表。

用法：python qmclient_scripts/generate_search_pinyin.py tmp/Unihan.zip
来源：https://www.unicode.org/Public/17.0.0/ucd/Unihan.zip
"""

import argparse
import unicodedata
from pathlib import Path
from zipfile import ZipFile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("unihan_zip", type=Path)
    args = parser.parse_args()
    with ZipFile(args.unihan_zip) as archive:
        readings = archive.read("Unihan_Readings.txt").decode()
    if "# Unicode Version 17.0.0" not in readings.splitlines()[:10]:
        parser.error("需要 Unicode 17.0.0 的 Unihan.zip")

    # 覆盖基本汉字和扩展 A，中间的非汉字保留空项。
    syllables = {"": 0}
    indices = [0] * (0xA000 - 0x3400)
    for line in readings.splitlines():
        if "\tkMandarin\t" not in line:
            continue
        point, _, reading = line.split("\t")
        code = int(point[2:], 16)
        if 0x3400 <= code < 0xA000:
            decomposed = unicodedata.normalize("NFD", reading.split()[0]).replace("u\u0308", "v")
            syllable = "".join(c for c in decomposed if not unicodedata.combining(c))
            if not syllable.isascii() or not syllable.isalpha():
                raise ValueError(reading)
            indices[code - 0x3400] = syllables.setdefault(syllable, len(syllables))

    output = Path(__file__).resolve().parents[1] / "src/game/client/QmUi/SettingsSearchPinyin.inc"
    lines = [
        "// 由 qmclient_scripts/generate_search_pinyin.py 生成。数据许可见 SettingsSearchPinyin.LICENSE。",
        "static constexpr const char *s_apPinyin[] = {",
    ]
    names = list(syllables)
    for i in range(0, len(names), 12):
        lines.append("\t" + ", ".join(f'\"{name}\"' for name in names[i:i + 12]) + ",")
    lines.extend(["};", "static constexpr uint16_t s_aPinyinIndices[] = {"])
    for i in range(0, len(indices), 24):
        lines.append("\t" + ", ".join(map(str, indices[i:i + 24])) + ",")
    output.write_text("\n".join([*lines, "};", ""]), encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()

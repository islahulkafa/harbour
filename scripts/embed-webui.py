import pathlib
import sys

def main() -> int:
    root = pathlib.Path(__file__).resolve().parent.parent
    html_path = root / "webui" / "dist" / "index.html"
    out_path = root / "src" / "api" / "web_ui_bundle.hpp"
    if not html_path.exists():
        print(f"Missing {html_path}", file=sys.stderr)
        return 1

    data = html_path.read_bytes()
    lines = [
        "#pragma once",
        "",
        "#include <cstddef>",
        "#include <string_view>",
        "",
        "namespace harbour {",
        "",
        "inline constexpr char kWebUiIndexBytes[] = {",
    ]
    for i in range(0, len(data), 16):
        chunk = data[i : i + 16]
        hex_vals = ", ".join(f"static_cast<char>(0x{b:02x})" for b in chunk)
        lines.append(f"    {hex_vals},")
    lines.extend([
        "};",
        "",
        "inline constexpr std::string_view kWebUiIndexHtml{kWebUiIndexBytes, sizeof(kWebUiIndexBytes)};",
        "",
        "} // namespace harbour",
        "",
    ])
    out_path.write_text("\n".join(lines), encoding="utf-8")
    print(f"Embedded {len(data)} bytes into {out_path}")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())

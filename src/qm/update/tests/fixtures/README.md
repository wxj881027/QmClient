# qm-update 外部真实形态测试夹具

这些二进制夹具固定用于验证 `qm-update` 能读取真实发布工具链产物，而不是只用 `zip` / `sevenz-rust2` 自写自读。打包路径与签名仍由 Rust 测试使用测试密钥生成。

- `python_zipfile_zip64.zip`
  - 生成器：Python 3.15.3 `zipfile.ZipFile(..., allowZip64=True)` + `ZipFile.open(..., force_zip64=True)` + `ZIP_DEFLATED`。
  - 用途：覆盖 CPython（外部 C zlib）Deflate 和 Zip64 本地头/BZip 结构；条目与 `EXTERNAL_FILES` 一致。
- `external_7z_cli_lzma2.7z`
  - 生成器：7-Zip 26.06 x64：
    `7z a -t7z -mx=5 -ms=off -m0=lzma2 external_7z_cli_lzma2.7z .`
  - 用途：与 `qmclient_scripts/sign_update_release.py` 的生产 7z 参数一致，覆盖外部 LZMA2 非 solid 归档和跨工具解包。
- `legacy_zip_0_6_6_miniz_oxide.zip`
  - 生成器：旧工具链 `zip 0.6.6` + `flate2 1.0.25` + `miniz_oxide 0.6.2`（`deflate = flate2/rust_backend`）。
  - 用途：旧 ZIP/Deflate 实现产物的交叉解压语料，验证新 `zip 9.7.3` + `zlib-rs` 能读取旧后端生成的归档。

条目集合（与 `src/qm/update/lib.rs` 测试中的 `EXTERNAL_FILES` 保持一致）：

- `DDNet.exe`：`external client`
- `DDNet-Server.exe`：`external server`
- `QmClient-Updater.exe`：`external updater`
- `storage.cfg`：`default policy`
- `data/languages/test.txt`：`translated text\n`
- `data/fonts/unicode-test.txt`：`中文测试\n`

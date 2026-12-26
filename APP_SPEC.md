# GAR113 Mod Installer — Spesifikasi Aplikasi PS4

Aplikasi homebrew PS4 untuk menginstal mod AFR langsung dari repo `gar113-afr-mods`.

## Target

- Title ID app: `GAR113001` (appid custom)
- Nama tampil: "GAR113 Mod Installer"
- Sumber data: `https://raw.githubusercontent.com/Gar113/gar113-afr-mods/main/manifest.json`
- File mod: `https://raw.githubusercontent.com/Gar113/gar113-afr-mods/main/<file>`

## Fitur

1. Baca `manifest.json` (daftar mod: `id`, `name`, `title_id`, `file`, `sha256`, `size`, `target_dir`).
2. Tampilkan daftar mod dengan nama game + title_id + ukuran.
3. Unduh zip terpilih (sceHttp), tampilkan progress.
4. Verifikasi sha256 file hasil unduhan terhadap manifest.
5. Ekstrak zip ke `/data/GoldHEN/AFR/<target_dir>/` (overwrite file yang sama).
6. Tampilkan status sukses; ingatkan user restart game total.
7. Tombol hapus mod terinstal (hapus folder `<target_dir>` yang terdaftar).

## Build

- Toolchain OpenOrbis (clang-orbis + OpenOrbis SDK), bahasa C/C++.
- UI sederhana (framebuffer langsung atau ImGui bawaan sample OpenOrbis).
- HTTP: `sceHttp*` dari libkernel/LibcOrbOrbis; dukungan HTTPS (TLS) wajib.
- Unzip: minizip (sudah ada di SDK/sample) atau implementasi DEFLATE minimal.
- SHA256: implementasi sendiri / crypto bawaan.
- Hasil build `.elf` → dibungkus jadi PKG aplikasi (fake-signed) pakai tool
  `orbis-pkg` / PUERTA, diinstall lewat ItemzFlow / Remote PKG Installer.

## Catatan izin path

Aplikasi homebrew di PS4 (GoldHEN) dapat menulis ke `/data/GoldHEN/AFR/…`
(preseden: Apollo Save Tool menulis ke `/data/apollo/…`).

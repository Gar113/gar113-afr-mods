# Build GAR113 Mod Installer (aplikasi PS4)

Status: source scaffold (`app/main.cpp`) sudah siap. Binary belum ter-build karena
toolchain OpenOrbis belum terinstall di mesin build. Langkah build:

## 1. Install toolchain OpenOrbis

- Unduh OpenOrbis-Toolbox dari https://github.com/OpenOrbis/OpenOrbis-Tools
  (atau paket toolchain resmi), ekstrak, set `OPENORBIS_SDK`.
- Butuh ruang disk kosong beberapa GB untuk toolchain + sample.

## 2. Build

Di folder `app/` (sesuaikan dengan Makefile sample SDK):

    make            # menghasilkan eboot.bin (ELF Orbis)

Perbaiki error compile pertama (tandai `TODO(verify)` di `main.cpp`):
inisialisasi sceVideoOut/scePad/sceHttp sesuai sample SDK yang dipakai,
dan ganti `draw_text` placeholder dengan sceFont/ImGui dari sample.

## 3. Bungkus jadi PKG aplikasi

- Siapkan folder PKG: `sce_sys/param.sfo` (title_id `GAR113001`,
  title "GAR113 Mod Installer", ikon dari `icon0.png` 512x512) + `eboot.bin`.
- Bungkus dengan `orbis-pkg` / PUERTA (fake-signed untuk GoldHEN):
  output `GAR113-ModInstaller_v1.0.0.pkg`.

## 4. Rilis

    gh release create v1.0.0 --title "GAR113 Mod Installer v1.0.0" \
      --notes "Installer mod AFR dari repo gar113-afr-mods" \
      GAR113-ModInstaller_v1.0.0.pkg

Pola rilis ini sama seperti "Indra Sundanese Patch"
(https://github.com/indrasundanese/crispy-rotary/releases).

## 5. Tes di PS4

Install PKG via ItemzFlow / Remote PKG Installer, jalankan app,
pilih mod Tekken 7 Subtitle, tunggu unduh + ekstrak selesai,
restart game Tekken-nya total.

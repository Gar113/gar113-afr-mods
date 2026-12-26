# GAR 113 — AFR Mods

Repository sumber mod AFR (GoldHEN/ItemzFlow) buatan **GAR 113**.
Manifest: `manifest.json` — daftar mod, file zip, sha256, dan folder tujuan instalasi.
File mod ada di folder `mods/`.

## Cara pasang manual (tanpa aplikasi)

1. Download zip mod dari folder `mods/` (sesuai `title_id` game-mu).
2. Ekstrak zip ke folder AFR di PS4: `/data/GoldHEN/AFR/CUSA06014/` (isi zip Tekken adalah folder `CUSA06014/…` + `CARA_PASANG.txt`, ekstrak di `/data/GoldHEN/AFR/`).
3. Restart game-nya total (Close Application dari dashboard, buka lagi).

## Aplikasi installer

Aplikasi PS4 "GAR113 Mod Installer" (dalam pengembangan, lihat `APP_SPEC.md`) membaca
`manifest.json` dari repo ini, mengunduh mod yang dipilih, memverifikasi sha256,
lalu mengekstraknya ke folder AFR yang sesuai.

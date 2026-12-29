# flow-gpusched

| [English](README.md) | **Bahasa Indonesia** | [简体中文](README_zh_CN.md) |
|---|---|---|

**flow-gpusched** adalah patch untuk driver kernel NVIDIA yang terbuka. Secara bawaan, firmware kartu grafis memberi giliran yang sama kepada program-program yang menggambar di sana, dan program yang menggambar sedikit harus menunggu program yang menggambar banyak. Patch ini membuat driver menentukan berapa lama dan seberapa sering setiap program boleh berjalan, dengan logika [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19) 5.3.19, sebuah penjadwal CPU.

Setiap program diberi skor menurut seberapa kritis latensinya. Program yang menggambar sebentar dan sering, misalnya desktop, pemutar video, atau game ringan, mendapat gilirannya lebih cepat, dan program yang membuat kartu grafis terus sibuk diinterupsi untuknya.

Proyek ini adalah saudara dari [flow-cpusched-mi4ag](https://github.com/galpt/flow-cpusched-mi4ag) dan [flow-cpusched-reno5f](https://github.com/galpt/flow-cpusched-reno5f), yang membawa logika yang sama ke penjadwal CPU sebuah router dan sebuah ponsel. Patch untuk kartu grafis AMD sedang direncanakan.

> [!NOTE]
> Patch ini diuji pada **satu kartu grafis**, yaitu GeForce RTX 3050 Laptop GPU. Hal-hal yang diuji dijelaskan di [Verifikasi](#verifikasi).

> [!IMPORTANT]
> Hindari memperbarui driver NVIDIA setelah flow dipasang. Pembaruan mengganti driver yang sudah di-patch dengan driver aslinya. Lihat [Pembaruan driver](#pembaruan-driver).

## Daftar isi

- [Perbandingan dengan perilaku bawaan](#perbandingan-dengan-perilaku-bawaan)
- [Persyaratan](#persyaratan)
- [Pemasangan](#pemasangan)
  - [Memeriksa apakah flow terpasang](#memeriksa-apakah-flow-terpasang)
  - [Pencopotan](#pencopotan)
  - [Pembaruan driver](#pembaruan-driver)
  - [Mematikan flow](#mematikan-flow)
- [Rancangan](#rancangan)
  - [Suspend](#suspend)
  - [Cara driver di-patch](#cara-driver-di-patch)
- [Verifikasi](#verifikasi)
- [Keterbatasan](#keterbatasan)
- [Lihat juga](#lihat-juga)
- [Lisensi](#lisensi)

## Perbandingan dengan perilaku bawaan

Tabel ini menunjukkan berapa lama sebuah program ringan menunggu setiap gambarnya. Program itu membutuhkan kartu grafis selama 4 ms per gambar dan menggambar 60 gambar per detik, di samping program-program yang menggambar secepat mungkin. Pengukuran dilakukan pada GeForce RTX 3050 Laptop GPU dengan driver 620.85.02.

| Di samping | Median waktu tunggu, flow | Median waktu tunggu, bawaan | Gambar terlambat, flow | Gambar terlambat, bawaan |
|---|---|---|---|---|
| Satu program dengan 12 ms per gambar | 5,8 ms | 10,5 ms | 0,3% | 0% |
| Tiga program dengan 12, 30, dan 100 ms per gambar | 12,7 ms | 146,8 ms | 23% | 97% |

Sebuah gambar dianggap terlambat jika membutuhkan lebih dari 16,7 ms, yaitu saat gambar berikutnya sudah harus dibuat. Keuntungan ini ada harganya, karena ketiga program berat secara keseluruhan menggambar lebih sedikit sementara program ringan mendapat gambarnya tepat waktu.

## Persyaratan

- Kartu grafis yang didukung oleh driver kernel NVIDIA yang terbuka, yaitu seri GeForce GTX 16, seri GeForce RTX 20, atau yang lebih baru
- Komputer x86-64
- Driver versi **620.85.02**, dari salah satu paket berikut:

| Distribusi | Paket driver |
|---|---|
| CachyOS, Arch Linux, dan distribusi turunannya | `nvidia-open-dkms` |
| Fedora 44 | `akmod-nvidia` dari [RPM Fusion](https://rpmfusion.org/Howto/NVIDIA) |
| Ubuntu 24.04 dan 26.04 | `nvidia-dkms-620-open` |

CachyOS juga menawarkan driver yang sudah jadi untuk kernel-kernelnya, dalam paket seperti `linux-cachyos-nvidia-open`. Flow tidak bisa ditambahkan ke paket itu, sehingga `nvidia-open-dkms` harus dipasang sebagai gantinya. Debian 13 tidak didukung, karena driver-nya adalah versi yang lebih lama. Sistem dengan image yang hanya bisa dibaca, seperti Fedora Silverblue dan Bazzite, juga tidak didukung.

## Pemasangan

```sh
git clone https://github.com/galpt/flow-gpusched.git
cd flow-gpusched
sudo ./flow-gpusched.sh install
```

Skrip ini menunjukkan apa yang akan dilakukannya, dan bertanya sebelum mengubah sesuatu. Skrip membangun ulang driver dengan flow, untuk setiap kernel terpasang yang memiliki driver tersebut dan header-nya. Jika gagal, skrip kembali ke driver asli. Flow mulai bekerja setelah komputer dinyalakan ulang.

Di Fedora dan Ubuntu, skrip juga mengunduh kode sumber driver dari NVIDIA, sekitar 25 MB, dan membandingkannya dengan checksum yang sudah diketahui.

### Memeriksa apakah flow terpasang

```sh
./flow-gpusched.sh status
```

Perintah ini berjalan tanpa akses root, dan tidak mengubah apa pun. Keluaran di komputer yang sedang menjalankan flow terlihat seperti ini:

```
Running driver:    620.85.02, with flow 5.3.19-r1, turned on
Installed driver:  620.85.02, built by DKMS
  Linux 7.3.9-1.1-devario-dev: with flow 5.3.19-r1

Flow is installed and running.
```

Jawabannya berasal dari driver itu sendiri, bukan dari catatan yang ditinggalkan oleh pemasangan. *Running driver* adalah driver yang sedang dipakai, yang menyebutkan versi flow-nya di `/proc/driver/nvidia/flow`. *Installed driver* adalah driver yang akan dipakai setelah komputer dinyalakan ulang, dan baris-baris di bawahnya menunjukkan untuk setiap kernel apakah berkas driver-nya berisi flow. Keduanya berbeda di antara pemasangan dan penyalaan ulang sesudahnya.

Untuk dipakai di skrip lain, status keluarnya adalah 0 jika flow terpasang, 3 jika tidak, dan 4 jika flow hanya terpasang sebagian atau untuk versi driver yang lain.

`install` dan `uninstall` melakukan pemeriksaan yang sama terlebih dahulu. Keduanya tidak mengubah apa pun jika flow sudah terpasang, atau memang tidak ada.

### Pencopotan

```sh
sudo ./flow-gpusched.sh uninstall
```

Skrip membangun ulang driver asli dan menghapus semua yang ditambahkannya. Driver asli mulai bekerja setelah komputer dinyalakan ulang.

### Pembaruan driver

**Hindari memperbarui driver NVIDIA selama flow terpasang.** Patch ini dibuat untuk satu versi driver. Ketika distribusi memasang versi yang lebih baru, driver yang sudah di-patch diganti dengan driver asli, dan kartu grafis dipakai tanpa flow. Komputer tetap bekerja, dan `./flow-gpusched.sh status` menunjukkan bahwa flow sudah tidak ada.

Untuk mendapatkan flow pada versi driver yang lebih baru, silakan [buka issue](https://github.com/galpt/flow-gpusched/issues/new/choose), dan minta agar versi tersebut didukung. Hal yang sama berlaku untuk distribusi Linux yang tidak ada di tabel [Persyaratan](#persyaratan).

Kernel baru bukan masalah. Distribusi membangun driver untuk kernel itu dengan flow, selama header kernel tersebut terpasang.

Paket-paket driver bisa ditahan agar tidak diperbarui. Semua paket driver harus tetap pada versi yang sama.

| Distribusi | Cara menahan driver |
|---|---|
| CachyOS, Arch Linux | Tambahkan paket-paket driver, seperti `nvidia-open-dkms` dan `nvidia-utils`, ke `IgnorePkg` di `/etc/pacman.conf` |
| Fedora | `sudo dnf versionlock add 'akmod-nvidia*' 'xorg-x11-drv-nvidia*'` |
| Ubuntu | `sudo apt-mark hold` dengan nama paket-paket `nvidia` dan `libnvidia` yang terpasang |

Pembaruan driver juga bisa memperbaiki masalah keamanan, dan driver lama mungkin tidak bisa dibangun untuk kernel yang jauh lebih baru. Karena itu, driver sebaiknya tidak ditahan lebih lama daripada waktu yang dibutuhkan sampai versi yang lebih baru didukung.

### Mematikan flow

Flow bisa dimatikan tanpa mencopotnya. Berkas berikut mematikannya mulai penyalaan ulang berikutnya:

```sh
echo 'options nvidia NVreg_RegistryDwords="RMFlowSched=0"' | sudo tee /etc/modprobe.d/flow-gpusched.conf
```

Jika initramfs komputer berisi driver NVIDIA, initramfs harus dibangun ulang sesudahnya. Menghapus berkas itu menyalakan flow kembali. Pada distribusi yang mengatur `NVreg_RegistryDwords` sendiri, pengaturan ini perlu ditambahkan ke pengaturan mereka, dipisahkan dengan titik koma.

## Rancangan

Kartu grafis berpindah-pindah di antara kelompok-kelompok channel, yang dipakai program untuk mengirim pekerjaannya. Sebuah kelompok bagi kartu grafis sama seperti sebuah task bagi CPU. Flow membaca dari log kartu grafis kapan setiap kelompok mulai dan berhenti, lalu menurunkan dari situ seberapa sering kelompok itu bangun dan berapa lama ia berjalan. Hasilnya adalah skor kekritisan latensinya.

Firmware kartu grafis tetap memilih sendiri kelompok berikutnya. Kira-kira setiap 10 ms, flow menentukan ulang cara kelompok-kelompok itu bergiliran, dan memberi tahu firmware apa yang berubah:

- Kelompok yang kritis terhadap latensi dan hanya sebentar membutuhkan kartu grafis ada di setiap putaran, dan boleh menyelesaikan pekerjaannya.
- Kelompok-kelompok yang membuat kartu grafis terus sibuk saling bergantian selama ada kelompok seperti itu. Gilirannya bisa sependek 0,5 ms, dan kartu grafis boleh menginterupsinya di tengah sebuah gambar.
- Tanpa kelompok yang kritis terhadap latensi, semua kelompok berbagi kartu grafis secara merata.

Kelompok yang programnya memilih pengaturannya sendiri dibiarkan apa adanya.

### Suspend

Program yang diinterupsi di tengah sebuah gambar dimatikan oleh kartu grafis jika komputer di-suspend pada saat itu. Hal ini juga terjadi dengan driver asli ketika sebuah program meminta sendiri interupsi semacam itu. Karena itu, sebelum suspend, flow menunggu sampai kartu grafis menyelesaikan gambar-gambar yang diminta, paling lama satu detik.

### Cara driver di-patch

`patches/nvidia` berisi satu patch untuk setiap versi driver yang didukung. Flow berada di berkas-berkasnya sendiri, `flow_calc.h` untuk rumus, `flow_policy.c` untuk keputusan, dan `kernel_graphics_flow.c` untuk hubungannya dengan driver.

Skrip tidak mengubah kode sumber di dalam paket driver. Apa yang ditambahkannya bergantung pada cara distribusi membangun driver:

- Dengan DKMS, berkas `/etc/dkms/nvidia-620.85.02.conf` menerapkan patch pada setiap pembangunan versi ini.
- Dengan akmods, tautan `/usr/src/akmods/nvidia-kmod.latest` menunjuk ke salinan paket driver yang sudah diubah.

Berkas-berkas lainnya ada di `/usr/src/flow-gpusched`. Sebagian distribusi mengirim inti driver tanpa kode sumbernya. Dalam hal ini, skrip membangun inti itu dari kode sumber yang diterbitkan NVIDIA untuk versi yang sama.

## Verifikasi

Hal-hal berikut diperiksa pada laptop dengan GeForce RTX 3050 Laptop GPU, CachyOS, dan Linux 7.3.9.

- Angka-angka di [Perbandingan dengan perilaku bawaan](#perbandingan-dengan-perilaku-bawaan) tetap sama setelah kartu grafis tertidur.
- Program yang menggambar saat suspend tetap berjalan sesudahnya, di samping dua dan tiga program berat.
- Skrip memasang flow, dan driver berjalan dengannya setelah komputer dinyalakan ulang.
- Log kernel tidak berisi kesalahan dari flow atau kartu grafis dalam pengujian ini.
- Bagian yang mengambil keputusan lulus 7,2 juta langkah acak di komputer tanpa kartu grafis, di mana memori habis dan panggilan ke firmware gagal secara acak.

Skrip diuji di dalam container dengan Arch Linux, Fedora 44, Ubuntu 24.04, dan Ubuntu 26.04. Di sana, driver dibangun dan dipasang dengan flow dan tanpa flow, dan semua berkas paket driver sama seperti semula sesudahnya. Pembangunan yang gagal, pemasangan yang terputus, pembaruan driver, dan kernel baru juga dicoba, meskipun tidak di setiap distribusi. Driver yang dibangun di sana tidak dijalankan pada kartu grafis.

Hibernasi, komputer dengan beberapa kartu NVIDIA, dan program yang menghitung dengan CUDA belum diuji.

## Keterbatasan

- Patch ini baru dipakai dengan satu kartu grafis.
- Flow tidak bisa memendekkan satu langkah gambar yang tidak diinterupsi oleh kartu grafis. Karena itu, di samping program yang sangat berat, sebagian gambar dari program ringan tetap terlambat.
- Program yang memiliki lebih dari satu detik pekerjaan yang menunggu ketika komputer di-suspend bisa dimatikan sesudahnya.
- Program yang mengizinkan interupsi untuk dirinya sendiri, tanpa memilih gilirannya, bisa mendapat pengaturan itu dua kali. Dalam pengujian dengan program yang memilih keduanya, versi sebelumnya membuat program semacam itu macet ketika ditutup.

## Lihat juga

- [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19), penjadwal CPU asal flow
- [Kode sumber modul kernel GPU NVIDIA yang terbuka untuk Linux](https://github.com/NVIDIA/open-gpu-kernel-modules)

## Lisensi

Proyek ini didistribusikan di bawah dua lisensi, masing-masing untuk bagiannya sendiri:

- Kode flow dan semua hal lain di repositori ini berada di bawah GNU General Public License, hanya versi 2 ([LICENSE-GPL](LICENSE-GPL)).
- Baris-baris driver NVIDIA di dalam patch berada di bawah Lisensi MIT ([LICENSE-MIT](LICENSE-MIT)).

Pengenal lisensi [SPDX](https://spdx.dev) untuk patch ini adalah `GPL-2.0-only AND MIT`. Driver yang dibangun dengan flow berisi kedua bagian itu, dan harus diteruskan di bawah GPL. Lihat [COPYRIGHT.md](COPYRIGHT.md) untuk rinciannya.

GPL adalah lisensi [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19), yang menjadi asal kode flow. Bentuk skor kekritisan latensinya sama dengan yang ada di [scx_lavd](https://github.com/sched-ext/scx/tree/main/scheds/rust/scx_lavd).

Kontribusi diterima di bawah lisensi yang sama dengan bagian yang diubahnya.

Proyek ini tidak berafiliasi dengan NVIDIA.

# flow-gpusched

| [English](README.md) | **Bahasa Indonesia** | [简体中文](README_zh_CN.md) |
|---|---|---|

**flow-gpusched** membuat Linux menjadwalkan kartu grafis dengan logika [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19) 5.3.19, sebuah penjadwal CPU. Proyek ini terdiri dari patch untuk dua bagian kernel:

| Bagian | Nama di skrip | Kartu grafis |
|---|---|---|
| Driver kernel NVIDIA yang terbuka | `nvidia` | NVIDIA |
| Penjadwal GPU milik Linux, yang juga dikenal sebagai penjadwal DRM | `drm` | AMD, dan kartu lain yang driver-nya memakai penjadwal ini |

Secara bawaan, program mendapat kartu grafis secara bergiliran atau sesuai urutan permintaannya, dan program yang menggambar sedikit harus menunggu program yang menggambar banyak. Patch ini membuat kernel menentukan program mana yang didahulukan, dan seberapa banyak kartu grafis yang boleh dipakainya sekaligus.

Setiap program diberi skor menurut seberapa kritis latensinya. Program yang menggambar sebentar dan sering, misalnya desktop, pemutar video, atau game ringan, mendapat gilirannya lebih cepat daripada program yang membuat kartu grafis terus sibuk.

Di kartu grafis NVIDIA, flow juga mengelola memori video. Ketika sebuah game membutuhkan lebih banyak daripada yang dimiliki kartu, flow mempertahankan apa yang dipakai game di sana, dan memindahkan apa yang tidak dipakai ke memori komputer. Keputusannya diambil dengan logika [multi-gen LRU](https://docs.kernel.org/admin-guide/mm/multigen_lru.html) (MGLRU) dari Linux. Lihat [Memori video](#memori-video).

> [!NOTE]
> Patch ini diuji pada **dua kartu grafis** di satu laptop, yaitu GeForce RTX 3050 Laptop GPU dan AMD Radeon 680M. Hal-hal yang diuji dijelaskan di [Verifikasi](#verifikasi).

> [!NOTE]
> Ini adalah branch `smarter-vram-management`, yang merupakan **versi uji**. Branch ini berisi semua yang ada di [branch utama](https://github.com/galpt/flow-gpusched/blob/main/README_id_ID.md), dan juga mengelola memori video kartu grafis NVIDIA. Hasil dari game dipersilakan dikirim sebagai [hasil pengujian](https://github.com/galpt/flow-gpusched/issues/new?template=test-result.yml).

> [!IMPORTANT]
> Hindari memperbarui driver NVIDIA setelah flow dipasang di dalamnya. Pembaruan mengganti driver yang sudah di-patch dengan driver aslinya. Lihat [Pembaruan driver](#pembaruan-driver).

## Daftar isi

- [Perbandingan dengan perilaku bawaan](#perbandingan-dengan-perilaku-bawaan)
- [Persyaratan](#persyaratan)
- [Pemasangan](#pemasangan)
  - [Memeriksa apakah flow terpasang](#memeriksa-apakah-flow-terpasang)
  - [Pencopotan](#pencopotan)
  - [Pembaruan driver](#pembaruan-driver)
  - [Pembaruan kernel](#pembaruan-kernel)
  - [Mematikan flow](#mematikan-flow)
- [Rancangan](#rancangan)
  - [Driver NVIDIA](#driver-nvidia)
  - [Memori video](#memori-video)
  - [Penjadwal GPU milik Linux](#penjadwal-gpu-milik-linux)
  - [Cara kernel di-patch](#cara-kernel-di-patch)
- [Verifikasi](#verifikasi)
- [Keterbatasan](#keterbatasan)
- [Penafian](#penafian)
- [Lihat juga](#lihat-juga)
- [Lisensi](#lisensi)

## Perbandingan dengan perilaku bawaan

Tabel-tabel ini menunjukkan berapa lama sebuah program ringan menunggu setiap gambarnya. Program itu membutuhkan kartu grafis selama 4 ms per gambar dan menggambar 60 gambar per detik, di samping program-program yang menggambar secepat mungkin. Sebuah gambar dianggap terlambat jika membutuhkan lebih dari 16,7 ms, yaitu saat gambar berikutnya sudah harus dibuat.

NVIDIA GeForce RTX 3050 Laptop GPU, driver 620.85.02:

| Di samping | Median waktu tunggu, flow | Median waktu tunggu, bawaan | Gambar terlambat, flow | Gambar terlambat, bawaan |
|---|---|---|---|---|
| Satu program dengan 12 ms per gambar | 5,8 ms | 10,5 ms | 0,3% | 0% |
| Tiga program dengan 12, 30, dan 100 ms per gambar | 12,7 ms | 146,8 ms | 23% | 97% |

AMD Radeon 680M, Linux 7.3.9:

| Di samping | Median waktu tunggu, flow | Median waktu tunggu, bawaan | Gambar terlambat, flow | Gambar terlambat, bawaan |
|---|---|---|---|---|
| Satu program dengan 12 ms per gambar | 22,3 ms | 39,6 ms | 95% | 99% |
| Satu program dengan 100 ms per gambar | 164 ms | 338 ms | 56% | 100% |
| Tiga program dengan 12, 30, dan 100 ms per gambar | 23 ms | 455 ms | 90% | 100% |

Kedua tabel ini tidak bisa dibandingkan satu sama lain. Chip AMD lebih lambat daripada waktu yang tertulis di tabel, karena program ringan menunggu 7,6 ms di sana meskipun berjalan sendirian. Chip itu juga harus menyelesaikan sebuah gambar sebelum bisa memulai gambar lain, sedangkan kartu NVIDIA tidak. Karena itu, sebagian besar gambar tetap terlambat, tetapi gambar-gambar itu selesai hingga 20 kali lebih cepat.

Keuntungan ini ada harganya, karena program-program berat secara keseluruhan menggambar lebih sedikit sementara program ringan mendapat gambarnya lebih cepat. Di samping program ringan, program dengan 12 ms per gambar menggambar 44 alih-alih 50 gambar per detik pada chip AMD.

Tabel berikut menunjukkan jumlah gambar per detik dari sebuah program yang berperilaku seperti game, di kartu NVIDIA dengan memori video 4 GB. Program itu berpindah dari satu tempat ke tempat lain, dan memakai bagian memori yang berbeda di setiap tempat.

| Memori program | Dipakai pada satu waktu | Batas | Flow | Bawaan |
|---|---|---|---|---|
| 4,6 GB | 1,3 GB | 120 per detik | 104 | 58 |
| 5,2 GB | 2,4 GB | 60 per detik | 33 | 29 |
| 4,7 GB | Semuanya | Tidak ada | 20 | 21 |
| 3,0 GB | Semuanya | Tidak ada | 52 | 52 |

Keuntungan ini juga ada harganya. Dalam satu atau dua detik pertama di tempat baru, flow mengembalikan apa yang dibutuhkan di sana, dan beberapa gambar memakan waktu lebih lama. Di baris pertama, 86 gambar per menit memakan waktu lebih dari 25 ms dengan flow, dan 29 tanpa flow. Di baris kedua, 92 gambar per menit memakan waktu lebih dari 50 ms dengan flow, dan tidak ada tanpa flow.

## Persyaratan

Skrip ini bekerja di komputer x86-64. Setiap bagian proyek ini memiliki persyaratannya sendiri, dan salah satunya bisa dipakai tanpa yang lain.

Untuk driver NVIDIA:

- Kartu grafis yang didukung oleh driver yang terbuka, yaitu seri GeForce GTX 16, seri GeForce RTX 20, atau yang lebih baru
- Driver versi **620.85.02**, dari salah satu paket berikut:

| Distribusi | Paket driver |
|---|---|
| CachyOS, Arch Linux, dan distribusi turunannya | `nvidia-open-dkms` |
| Fedora 44 | `akmod-nvidia` dari [RPM Fusion](https://rpmfusion.org/Howto/NVIDIA) |
| Ubuntu 24.04 dan 26.04 | `nvidia-dkms-620-open` |

CachyOS juga menawarkan driver yang sudah jadi untuk kernel-kernelnya, dalam paket seperti `linux-cachyos-nvidia-open`. Paket `nvidia-open` milik Arch Linux juga sejenis. Flow tidak bisa ditambahkan ke paket-paket itu. Karena itu, skrip menggantinya dengan `nvidia-open-dkms`, yang membangun driver versi yang sama di komputer, beserta header kernelnya. Skrip bertanya terlebih dahulu, dan mengembalikan driver siap pakai itu jika ada yang gagal. Debian 13 tidak didukung, karena driver-nya adalah versi yang lebih lama.

Pengelolaan memori video disertakan dalam bagian NVIDIA, dan membutuhkan lebih banyak daripada bagian lainnya:

- Kartu grafis seri GeForce RTX 30 atau yang lebih baru, karena kartu yang lebih lama tidak memberi tahu flow memori mana yang dipakainya. Di kartu itu, flow hanya melakukan penjadwalan.
- Game 64-bit yang memakai Vulkan, dan mengizinkan driver memindahkan memorinya. Ini mencakup game Windows yang berjalan melalui DXVK atau VKD3D-Proton, seperti di Proton.
- Kompiler C dan `make`, yang juga dibutuhkan oleh paket driver

Untuk penjadwal GPU milik Linux:

- Kartu grafis yang driver-nya memakai penjadwal ini, seperti `amdgpu` untuk kartu grafis AMD
- **Linux 7.3** atau **7.4**, beserta header kernel tersebut
- DKMS, `patch`, dan `make`, dari paket `dkms`, `patch`, dan `make`

Arch Linux, CachyOS, dan Fedora 44 memiliki kernel seperti itu. Kernel Ubuntu 24.04, Ubuntu 26.04, dan Debian 13 lebih lama. Jika Secure Boot aktif, kunci yang dipakai DKMS untuk menandatangani modul harus sudah didaftarkan.

Sistem dengan image yang hanya bisa dibaca, seperti Fedora Silverblue dan Bazzite, tidak didukung.

## Pemasangan

```sh
git clone -b smarter-vram-management https://github.com/galpt/flow-gpusched.git
cd flow-gpusched
sudo ./flow-gpusched.sh install
```

Skrip ini menunjukkan apa yang akan dilakukannya, dan bertanya sebelum mengubah sesuatu. Skrip menambahkan flow ke setiap bagian yang dipakai komputer, untuk setiap kernel terpasang yang didukung dan memiliki header-nya. Jika gagal, skrip kembali ke versi asli. Flow mulai bekerja setelah komputer dinyalakan ulang.

Untuk memilih satu bagian saja, namanya bisa ditambahkan, seperti `sudo ./flow-gpusched.sh install drm`. Hal yang sama berlaku untuk `status` dan `uninstall`.

Untuk driver NVIDIA di Fedora dan Ubuntu, skrip juga mengunduh kode sumber driver dari NVIDIA, sekitar 25 MB, dan membandingkannya dengan checksum yang sudah diketahui.

Di sebuah laptop dengan Ryzen 7 6800H dan satu kernel, penjadwal GPU terpasang dalam waktu sekitar 20 detik, dan kompilasi driver NVIDIA memakan waktu sekitar satu menit. Waktunya lebih lama dengan prosesor yang lebih lambat, dan dengan setiap kernel tambahan. Pencopotan bagian NVIDIA seharusnya memakan waktu yang kurang lebih sama dengan pemasangannya, karena driver asli dikompilasi lagi.

### Memeriksa apakah flow terpasang

```sh
./flow-gpusched.sh status
```

Perintah ini berjalan tanpa akses root, dan tidak mengubah apa pun. Keluaran di komputer yang sedang menjalankan flow terlihat seperti ini:

```
== NVIDIA driver ==
Running driver:    620.85.02, with flow 5.3.19-r3, turned on
Installed driver:  620.85.02, built by DKMS
  Linux 7.3.9-1.1-devario-dev: with flow 5.3.19-r3
Video memory:      managed by the layer of flow 5.3.19-r3
Flow is installed and running.

== GPU scheduler of Linux ==
Running scheduler:   with flow 5.3.19-r2, turned on, used by amdgpu
Installed scheduler:
  Linux 7.3.9-1.1-devario-dev: with flow 5.3.19-r2
Flow is installed and running.
```

Jawabannya berasal dari driver dan penjadwal itu sendiri, bukan dari catatan yang ditinggalkan oleh pemasangan. *Running* berarti yang sedang dipakai, yang menyebutkan versi flow-nya di `/proc/driver/nvidia/flow` dan `/sys/module/gpu_sched/version`. *Installed* berarti yang akan dipakai setelah komputer dinyalakan ulang, dan baris-baris di bawahnya menunjukkan untuk setiap kernel apakah berkasnya berisi flow. Keduanya berbeda di antara pemasangan dan penyalaan ulang sesudahnya.

Angka setelah `5.3.19`, yaitu versi scx_flow, menghitung rilis setiap bagian secara terpisah, sehingga angka kedua bagian bisa berbeda.

Untuk dipakai di skrip lain, status keluarnya adalah 0 jika flow terpasang, 3 jika tidak, dan 4 jika flow hanya terpasang sebagian atau dalam versi lain. Bagian yang tidak didukung di komputer itu tidak dihitung.

`install` dan `uninstall` melakukan pemeriksaan yang sama terlebih dahulu. Keduanya tidak mengubah apa pun jika flow sudah terpasang, atau memang tidak ada.

### Pencopotan

```sh
sudo ./flow-gpusched.sh uninstall
```

Skrip membangun ulang driver NVIDIA asli, mengembalikan penjadwal GPU asli, dan menghapus semua yang ditambahkannya. Versi asli mulai bekerja setelah komputer dinyalakan ulang.

Jika skrip telah mengganti driver NVIDIA yang siap pakai, driver itu dikembalikan. DKMS dan header kernel tetap terpasang, karena driver lain bisa membutuhkannya. Jika ada kernel yang driver-nya tidak diganti oleh skrip, seperti kernel yang dipasang kemudian, `nvidia-open-dkms` juga tetap terpasang, tanpa flow.

### Pembaruan driver

**Hindari memperbarui driver NVIDIA selama flow terpasang di dalamnya.** Patch ini dibuat untuk satu versi driver. Ketika distribusi memasang versi yang lebih baru, driver yang sudah di-patch diganti dengan driver asli, dan kartu grafis dipakai tanpa flow. Komputer tetap bekerja, dan `./flow-gpusched.sh status` menunjukkan bahwa flow sudah tidak ada.

Untuk mendapatkan flow pada versi driver yang lebih baru, silakan [buka issue](https://github.com/galpt/flow-gpusched/issues/new/choose), dan minta agar versi tersebut didukung. Hal yang sama berlaku untuk distribusi Linux yang tidak ada di tabel [Persyaratan](#persyaratan).

Paket-paket driver bisa ditahan agar tidak diperbarui. Semua paket driver harus tetap pada versi yang sama.

| Distribusi | Cara menahan driver |
|---|---|
| CachyOS, Arch Linux | Tambahkan paket-paket driver, seperti `nvidia-open-dkms` dan `nvidia-utils`, ke `IgnorePkg` di `/etc/pacman.conf` |
| Fedora | `sudo dnf versionlock add 'akmod-nvidia*' 'xorg-x11-drv-nvidia*'` |
| Ubuntu | `sudo apt-mark hold` dengan nama paket-paket `nvidia` dan `libnvidia` yang terpasang |

> [!TIP]
> Di CachyOS dan Arch Linux, satu baris di bagian `[options]` pada `/etc/pacman.conf` sudah cukup. `sudo pacman -Syu` kemudian melewati paket-paket ini, dan memperbarui yang lainnya, termasuk kernel. Jika `lib32-nvidia-utils` atau `nvidia-settings` terpasang, paket itu harus ditambahkan ke baris tersebut.
>
> ```
> IgnorePkg = nvidia-open-dkms nvidia-utils
> ```

Pembaruan driver juga bisa memperbaiki masalah keamanan, dan driver lama mungkin tidak bisa dibangun untuk kernel yang jauh lebih baru. Karena itu, driver sebaiknya tidak ditahan lebih lama daripada waktu yang dibutuhkan sampai versi yang lebih baru didukung.

### Pembaruan kernel

Kernel baru bukan masalah bagi driver NVIDIA. Distribusi membangun driver untuk kernel itu dengan flow, selama header kernel tersebut terpasang.

Hal yang sama berlaku untuk penjadwal GPU dengan versi Linux 7.3 atau 7.4 yang lebih baru. Kernel dari seri berikutnya, seperti 7.5, dipakai dengan penjadwal bawaannya, dan `./flow-gpusched.sh status` menunjukkan bahwa kernel itu tidak didukung. Untuk mendapatkan flow di sana, silakan [buka issue](https://github.com/galpt/flow-gpusched/issues/new/choose).

### Mematikan flow

Flow bisa dimatikan tanpa mencopotnya.

Untuk penjadwal GPU milik Linux, opsi kernel `gpu_sched.sched_policy=1` memilih penjadwal bawaan. Opsi ini juga bisa diketik di menu boot untuk satu kali penyalaan, yang membantu jika layar tetap hitam.

Untuk driver NVIDIA, berkas berikut mematikan flow mulai penyalaan ulang berikutnya:

```sh
echo 'options nvidia NVreg_RegistryDwords="RMFlowSched=0"' | sudo tee /etc/modprobe.d/flow-gpusched.conf
```

Jika initramfs komputer berisi driver NVIDIA, initramfs harus dibangun ulang sesudahnya. Menghapus berkas itu menyalakan flow kembali. Pada distribusi yang mengatur `NVreg_RegistryDwords` sendiri, pengaturan ini perlu ditambahkan ke pengaturan mereka, dipisahkan dengan titik koma.

Pengelolaan memori video bisa dimatikan untuk satu program dengan variabel lingkungan `DISABLE_FLOW_VRAM=1`. Di opsi peluncuran sebuah game di Steam, penulisannya adalah:

```sh
DISABLE_FLOW_VRAM=1 %command%
```

## Rancangan

### Driver NVIDIA

Kartu grafis berpindah-pindah di antara kelompok-kelompok channel, yang dipakai program untuk mengirim pekerjaannya. Sebuah kelompok bagi kartu grafis sama seperti sebuah task bagi CPU. Flow membaca dari log kartu grafis kapan setiap kelompok mulai dan berhenti, lalu menurunkan dari situ seberapa sering kelompok itu bangun dan berapa lama ia berjalan. Hasilnya adalah skor kekritisan latensinya.

Firmware kartu grafis tetap memilih sendiri kelompok berikutnya. Kira-kira setiap 10 ms, flow menentukan ulang cara kelompok-kelompok itu bergiliran, dan memberi tahu firmware apa yang berubah:

- Kelompok yang kritis terhadap latensi dan hanya sebentar membutuhkan kartu grafis ada di setiap putaran, dan boleh menyelesaikan pekerjaannya.
- Kelompok-kelompok yang membuat kartu grafis terus sibuk saling bergantian selama ada kelompok seperti itu. Gilirannya bisa sependek 0,5 ms, dan kartu grafis boleh menginterupsinya di tengah sebuah gambar.
- Tanpa kelompok yang kritis terhadap latensi, semua kelompok berbagi kartu grafis secara merata.

Kelompok yang programnya memilih pengaturannya sendiri dibiarkan apa adanya.

Program yang diinterupsi di tengah sebuah gambar dimatikan oleh kartu grafis jika komputer di-suspend pada saat itu. Hal ini juga terjadi dengan driver asli ketika sebuah program meminta sendiri interupsi semacam itu. Karena itu, sebelum suspend, flow menunggu sampai kartu grafis menyelesaikan gambar-gambar yang diminta, paling lama satu detik.

### Memori video

Ketika memori video penuh, driver asli menaruh memori baru sebuah game di memori komputer, dan membiarkannya di sana. Kartu grafis membacanya melalui bus PCI Express yang jauh lebih lambat, bahkan ketika memori video dipenuhi memori yang tidak dipakai game.

Di sini, flow terdiri dari dua bagian:

- **Driver** membuat kartu grafis menghitung memori mana yang dipakainya, dan menyediakan hasilnya untuk setiap program di `/proc/driver/nvidia/gpus/*/flow_memory`. Sebuah program hanya melihat memorinya sendiri di sana. Driver juga memindahkan memori dalam waktu lebih singkat, dan memberi memori yang kembali jenis halaman (*page kind*) yang sama seperti sebelumnya. Tanpa itu, membacanya sampai enam kali lebih lambat.
- **Layer** adalah pustaka yang dimuat Vulkan ke setiap program, seperti halnya MangoHud. Layer membaca daftar dari driver kira-kira setiap 0,6 detik, menentukan apa yang seharusnya berada di memori video, dan memintanya kepada driver dengan prioritas dari `VK_EXT_pageable_device_local_memory`. Layer tidak melakukan apa pun di program yang tidak memakai ekstensi ini, di kartu grafis lain, dan dengan driver lain.

Keputusannya adalah keputusan MGLRU di Linux 7.3. Memori berada di paling banyak empat generasi menurut kapan terakhir dipakai, dan generasi tertua keluar lebih dahulu. Tier, pengendali PID, dan jarak sampai memori dipakai lagi melindungi apa yang akan segera kembali. Memori yang dipakai dalam satu detik terakhir tidak pernah keluar.

Memori video berbeda dari memori yang menjadi sasaran MGLRU, sehingga flow berbeda darinya dalam hal-hal ini:

| | MGLRU | Flow |
|---|---|---|
| Satuan | Halaman 4 KB atau folio yang lebih besar | Alokasi utuh sebuah game, dihitung dalam halaman 64 KB |
| Sumber tentang apa yang dipakai | Tabel halaman | Penghitung akses kartu grafis, untuk setiap 2 MB |
| Memori yang dipakai | Setiap akses dihitung | Lebih dari seperempat alokasi dalam satu detik terakhir |
| Jenis | Anonim dan berkas | Apa yang ditulis kartu grafis, seperti render target, dan apa yang dimuat, seperti tekstur |
| Tetangga memori yang dipakai | Ikut diperiksa | Tidak diperiksa |
| Kelompok | Satu untuk setiap cgroup memori | Satu untuk setiap game |
| Penuaan | Ketika memori kurang, atau atas permintaan | Setiap 1,2 detik |
| Ketika semua memori dipakai | Sebuah program dihentikan | Tidak ada yang dipindahkan |
| Pengeluaran | Oleh kernel sendiri | Oleh driver, yang hanya bisa diminta oleh flow |

Hal-hal yang sama sekali tidak ada di MGLRU berasal dari poin terakhir, dan dari waktu yang dibutuhkan sebuah pemindahan:

- Satu alokasi dipindahkan dalam satu waktu, dengan jeda sesudahnya, dan paling banyak 256 MB sedang dalam perjalanan. Yang lebih kecil didahulukan.
- Alokasi yang kembali tinggal selama setidaknya 3 detik, dan lebih lama setiap kali harus kembali lagi.
- Alokasi yang tidak diambil oleh driver dibiarkan selama 30 detik, dan lebih lama setiap kali.
- Prioritas yang dipilih game dipertahankan. Memori dengan prioritas lebih tinggi tidak pernah keluar demi memori dengan prioritas lebih rendah.
- 96 MB dari memori video tetap kosong untuk driver itu sendiri.
- Memori yang bisa ditulis oleh CPU, atau dipakai bersama oleh beberapa program, tidak dipindahkan.

### Penjadwal GPU milik Linux

Driver seperti `amdgpu` menyerahkan pekerjaannya ke penjadwal yang dipakai bersama, yaitu modul `gpu-sched`. Secara bawaan, penjadwal ini mengirim pekerjaan ke kartu grafis sesuai urutan kedatangannya, dan selalu menyiapkan satu pekerjaan lagi yang menunggu di sana. Kartu grafis tidak menginterupsi sebuah pekerjaan untuk pekerjaan lain, sehingga program ringan menunggu semua yang dikirim sebelum pekerjaannya sendiri.

Program yang mengirim pekerjaan bagi penjadwal ini sama seperti sebuah task bagi CPU. Flow mengubah dua hal:

- Pekerjaan dari program yang kritis terhadap latensi didahulukan. Yang lain menyusul menurut tenggat virtualnya, dan program yang sudah menunggu terlalu lama mendapat gilirannya di antaranya.
- Selama ada program yang kritis terhadap latensi, program lain tidak boleh mengirim pekerjaan lebih awal, kecuali jika sisa pekerjaan kartu grafis kurang dari 0,5 ms. Hal yang sama berlaku untuk program yang menghitung lama selama ada program yang tidak demikian.

Sebuah pekerjaan selalu dikirim jika kartu grafis tidak punya pekerjaan, sehingga kartu grafis tidak menganggur selama masih ada pekerjaan. Pekerjaan dari kernel sendiri tetap pada urutannya. Flow adalah kebijakan baru di penjadwal ini, di samping kebijakan yang sudah ada.

Sebelum suspend, `amdgpu` menunggu pekerjaan yang sudah berada di kartu grafis, tetapi tidak menunggu pekerjaan yang masih mengantre di penjadwal. Pekerjaan itu bisa sampai ke kartu grafis ketika kartu itu sedang dimatikan. Karena itu, flow membuat penjadwal menyelesaikan semua pekerjaan yang mengantre terlebih dahulu, setelah program-program dihentikan, dan sebelum perangkat apa pun di-suspend. Hal ini juga berlaku ketika kebijakan lain dipilih. Jika kartu grafis masih memiliki pekerjaan setelah 10 detik, suspend dibatalkan, dan komputer tetap menyala.

Driver `xe` dan `nouveau` memakai penjadwal tersendiri untuk setiap program, sehingga flow tidak bisa berbuat banyak di sana. Driver `i915` tidak memakai penjadwal ini.

### Cara kernel di-patch

`patches/nvidia` berisi satu patch untuk setiap versi driver yang didukung. Di dalam patch ini, flow berada di berkas-berkasnya sendiri, `flow_calc.h` untuk rumus, `flow_policy.c` untuk keputusan, dan `kernel_graphics_flow.c` untuk hubungannya dengan driver. Untuk memori video, `flow_counter.c` membaca penghitung akses, `flow_memory.c` menyimpan daftarnya, dan `nv-flow-pages.c` menyiapkan memori untuk pemindahan.

`vram` berisi layer. MGLRU berada di `flow_lru.c`, di mana fungsi-fungsinya bernama sama dengan aslinya, `flow_vram.c` menentukan apa yang dipindahkan, dan `layer.c` adalah hubungannya dengan Vulkan. Skrip membangunnya, dan menaruhnya di `/usr/local/lib/flow-gpusched`. Berkas `/etc/vulkan/implicit_layer.d/flow_vram.json` memberitahukannya kepada Vulkan.

`patches/nvidia/fixes` berisi perbaikan untuk kesalahan di driver itu sendiri yang belum dirilis oleh NVIDIA. Kesalahan ini terutama muncul di dalam game dan ketika memori kartu grafis hampir penuh, dan pengguna banyak kartu grafis [melaporkannya kepada NVIDIA](https://github.com/NVIDIA/open-gpu-kernel-modules/issues/1540). Untuk 620.85.02, ada empat perbaikan:

| Perbaikan | Kesalahan | Pembuat |
| --- | --- | --- |
| `1-failed-mappings.patch` | Seluruh desktop macet, atau kernel crash, setelah pemetaan memori gagal | [Bruno Magalhães](https://github.com/NVIDIA/open-gpu-kernel-modules/pull/1542) |
| `2-partial-unmaps.patch` | `Failed to insert new mapping node` di log kernel, setelah program melepas pemetaan sebagian memorinya | [yzhelezko](https://github.com/NVIDIA/open-gpu-kernel-modules/pull/1705) |
| `3-shifted-unmaps.patch` | `can't update VA space for mapping`, setelah permintaan untuk melepas pemetaan memori dengan alamat yang sedikit terlalu tinggi | [yzhelezko](https://github.com/NVIDIA/open-gpu-kernel-modules/pull/1706) |
| `4-replaced-mappings.patch` | `can't update VA space for mapping`, ketika memori yang sama dipetakan lagi dengan flag yang berbeda | flow-gpusched, dari [rekaman Fardouk-14](https://github.com/NVIDIA/open-gpu-kernel-modules/pull/1542#issuecomment-8255828975) |

Skrip tidak menambahkan perbaikan yang sudah ada di kode sumber dari distribusi, seperti perbaikan pertama di CachyOS.

`patches/linux` berisi satu patch untuk setiap seri Linux yang didukung, dan `sources` berisi berkas-berkas penjadwal yang di-patch, seperti yang diterbitkan bersama Linux 7.3.11 dan 7.4. Flow berada di `sched_flow_calc.h` untuk rumus, `sched_flow.c` untuk keputusan, dan `sched_suspend.c` untuk pekerjaan sebelum suspend. Struktur data yang dipakai bersama oleh driver dan penjadwal tetap sama, sehingga hanya penjadwalnya yang perlu dibangun, bukan seluruh kernel. Pembangunan berhenti jika struktur di sebuah kernel berbeda.

Skrip tidak mengubah kode sumber di dalam paket driver NVIDIA. Apa yang ditambahkannya bergantung pada cara distribusi membangun driver:

- Dengan DKMS, berkas `/etc/dkms/nvidia-620.85.02.conf` menerapkan patch pada setiap pembangunan versi ini.
- Dengan akmods, tautan `/usr/src/akmods/nvidia-kmod.latest` menunjuk ke salinan paket driver yang sudah diubah.

Penjadwal GPU milik Linux adalah paket DKMS tersendiri, `flow-gpu-sched`. DKMS menyimpan modul aslinya, dan mengembalikannya ketika paket itu dihapus.

Berkas-berkas lainnya untuk driver NVIDIA ada di `/usr/src/flow-gpusched`. Sebagian distribusi mengirim inti driver itu tanpa kode sumbernya. Dalam hal ini, skrip membangun inti itu dari kode sumber yang diterbitkan NVIDIA untuk versi yang sama.

## Verifikasi

Hal-hal berikut diperiksa pada laptop dengan GeForce RTX 3050 Laptop GPU, AMD Radeon 680M yang menggambar desktop, CachyOS, dan Linux 7.3.9.

- Angka-angka di [Perbandingan dengan perilaku bawaan](#perbandingan-dengan-perilaku-bawaan) tetap sama pada kartu NVIDIA setelah kartu itu tertidur, dan pada pengukuran kedua di chip AMD.
- Program yang menggambar di kartu NVIDIA saat suspend tetap berjalan sesudahnya, di samping dua dan tiga program berat.
- Skrip memasang flow, dan driver serta penjadwal berjalan dengannya setelah komputer dinyalakan ulang.
- Log kernel tidak berisi kesalahan dari flow atau kartu grafis dalam pengujian ini.
- Bagian yang mengambil keputusan untuk driver NVIDIA lulus 7,2 juta langkah acak di komputer tanpa kartu grafis, di mana memori habis dan panggilan ke firmware gagal secara acak.

Penjadwal GPU milik Linux juga diuji di mesin virtual dengan kartu grafis tiruan. Pengujian milik kernel sendiri untuk penjadwal ini lulus di Linux 7.3.9 dan 7.4, dan program-program yang datang, pergi, dan dihentikan secara acak tidak kehilangan satu pekerjaan pun. Pemeriksaan memori dan penguncian milik kernel tidak melaporkan apa pun tentang flow. Salah satu pengujian milik kernel memiliki kesalahan memori di keduanya, dengan maupun tanpa flow. Modul untuk paket Linux 7.4-rc7 dari CachyOS juga berjalan di sana.

Skrip diuji di dalam container dengan Arch Linux, CachyOS, Fedora 44, Ubuntu 24.04, dan Ubuntu 26.04. Di sana, kedua bagian dibangun dan dipasang dengan flow lalu dicopot lagi sejauh distribusi itu didukung, dan semua berkas sama seperti semula sesudahnya. Pembangunan yang gagal, pemasangan yang terputus, pembaruan driver, dan kernel baru juga dicoba, meskipun tidak di setiap distribusi. Di Arch Linux dan CachyOS, driver NVIDIA siap pakai diganti dan dikembalikan, dan di CachyOS juga setelah kegagalan dan interupsi. Hasil pembangunan di sana tidak dijalankan pada kartu grafis.

Perbaikan untuk driver yang macet diperiksa dengan pengujian dari pembuatnya, yang menjalankan kode driver tanpa kartu grafis. Pengujian itu tidak pernah selesai dengan kode sumber asli 620.85.02, dan lulus dengan perbaikan ini. Perbaikan lainnya diperiksa di GeForce RTX 3050 Laptop GPU dengan program yang mengirim permintaan pemicu kesalahan itu ke driver. Driver menjalankannya, dan tetap menolak permintaan yang memang harus gagal. Sesudah itu sebuah game berjalan selama 15 menit, lebih dari empat menit di antaranya dengan memori kartu hampir penuh, dan log kernel tidak berisi satu pun kesalahan tersebut.

Dengan flow 5.3.19-r2 di penjadwal GPU milik Linux, laptop tidur dan bangun secara normal empat kali dari empat percobaan ketika program-program dengan 4, 12, dan 100 ms per gambar membuat chip AMD sibuk sepenuhnya. Program-program itu tetap berjalan sesudahnya, dan waktu tunggunya tetap sama. Dengan rilis sebelumnya, 5.3.19-r1, laptop tidak bangun kembali dari pengujian yang sama, baik dengan flow maupun dengan kebijakan bawaan dari penjadwal yang sudah di-patch, `gpu_sched.sched_policy=1`. Penjadwal tanpa patch belum diuji dengan cara ini. Di mesin virtual, tanpa perubahan ini ada pekerjaan yang sampai ke kartu tiruan ketika kartu itu sudah dimatikan, dan dengan perubahan ini tidak ada.

Pengelolaan memori video diperiksa di GeForce RTX 3050 Laptop GPU, dengan program di tabel terakhir pada perbandingan, dan dengan game inZOI. Program lain mengambil sebagian memori video di sana, sehingga game itu tidak muat. Dalam empat menit, dengan versi uji dari sesaat sebelum rilis, game itu menggambar 44,0 gambar per detik dengan flow dan 42,9 tanpa flow, dan 7 gambar memakan waktu lebih dari 60 ms dengan flow dan satu tanpa flow. inZOI memakai sebagian besar memorinya sepanjang waktu, sehingga hanya sedikit yang bisa dipindahkan oleh flow. Layer juga dimuat di dalam container Steam Linux Runtime 3 dan 4, tempat Proton menjalankan game. Layer pun lulus simulasi game di komputer tanpa kartu grafis, di mana pemindahan gagal secara acak.

Hibernasi, komputer dengan beberapa kartu NVIDIA, program yang menghitung dengan CUDA, dan driver selain `amdgpu` belum diuji.

## Keterbatasan

- Patch ini baru dipakai dengan dua kartu grafis.
- Pengelolaan memori video membantu jika sebuah game memiliki memori yang tidak dipakainya. Jika game memakai lebih banyak daripada yang muat pada saat yang sama, flow tidak membantu, dan game itu bisa sedikit lebih lambat daripada tanpa flow.
- Beberapa gambar memakan waktu lebih lama setelah perpindahan tempat di dalam game, seperti yang ditunjukkan di [perbandingan](#perbandingan-dengan-perilaku-bawaan).
- Memori video dari game 32-bit, game yang memakai OpenGL, dan program yang dipasang dengan Flatpak tidak dikelola.
- Perbaikan di `patches/nvidia/fixes` mencakup penyebab yang sudah diketahui dari kesalahan di atas. Penyebab lain mungkin ada. Issue yang disertai log kernel membantu menemukannya.
- Suspend pada komputer yang kartu grafis AMD-nya sedang sibuk baru diuji di satu laptop. Tanpa flow, atau dengan 5.3.19-r1, lebih aman menutup game dan program lain yang banyak menggambar sebelum suspend.
- Flow tidak bisa memendekkan satu langkah gambar yang tidak diinterupsi oleh kartu grafis. Pada penjadwal GPU milik Linux, langkah itu adalah satu pekerjaan utuh. Karena itu, di samping program yang berat, gambar dari program ringan tetap bisa terlambat.
- Pada kartu NVIDIA, program yang memiliki lebih dari satu detik pekerjaan yang menunggu ketika komputer di-suspend bisa dimatikan sesudahnya.
- Pada kartu NVIDIA, program yang mengizinkan interupsi untuk dirinya sendiri, tanpa memilih gilirannya, bisa mendapat pengaturan itu dua kali. Dalam pengujian dengan program yang memilih keduanya, versi sebelumnya membuat program semacam itu macet ketika ditutup.

## Penafian

Tujuan flow-gpusched adalah kinerja yang lebih tinggi melalui perangkat lunak yang lebih baik ketika perangkat kerasnya terbatas. Memori, penyimpanan, dan kartu grafis mahal harganya, dan tidak semua orang bisa membeli komputer yang lebih baik untuk memainkan game dengan lancar.

Bagian ini terutama ditujukan kepada para pengembang game dan perangkat lunak anti-cheat. Layer untuk memori video dimuat ke dalam game, dengan cara yang sama seperti MangoHud dan layer Vulkan lainnya. Layer melihat berapa banyak memori grafis yang dialokasikan sebuah game dan bagian mana yang dipakai kartu, dan meminta driver mempertahankannya di memori video.

- Layer tidak membaca atau mengubah isi memori sebuah game, berkasnya, atau lalu lintas jaringannya.
- Layer tidak mengubah apa yang digambar sebuah game, dan tidak memberi pemain informasi maupun keunggulan atas pemain lain.
- Layer tidak bersembunyi. Namanya `VK_LAYER_FLOW_vram`, dan seluruh kode sumbernya ada di repositori ini.

Apakah sebuah game menerima layer Vulkan ditentukan oleh pengembangnya. Pemain yang ragu bisa [mematikan layer](#mematikan-flow) untuk sebuah game. Pengembang yang memiliki pertanyaan atau kekhawatiran dipersilakan [membuka issue](https://github.com/galpt/flow-gpusched/issues/new/choose).

## Lihat juga

- [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19), penjadwal CPU asal flow
- [flow-cpusched-mi4ag](https://github.com/galpt/flow-cpusched-mi4ag), flow sebagai penjadwal CPU sebuah router
- [ultra-kernel-reno5f](https://github.com/galpt/ultra-kernel-reno5f), flow untuk CPU dan chip grafis sebuah ponsel
- [Multi-gen LRU](https://docs.kernel.org/admin-guide/mm/multigen_lru.html) di dokumentasi Linux
- [Kode sumber modul kernel GPU NVIDIA yang terbuka untuk Linux](https://github.com/NVIDIA/open-gpu-kernel-modules)
- [Penjadwal GPU DRM](https://docs.kernel.org/gpu/drm-mm.html#gpu-scheduler) di dokumentasi Linux

## Lisensi

Proyek ini didistribusikan di bawah dua lisensi, masing-masing untuk bagiannya sendiri:

- Kode flow dan semua hal lain di repositori ini berada di bawah GNU General Public License, hanya versi 2 ([LICENSE-GPL](LICENSE-GPL)).
- Baris-baris driver NVIDIA di dalam patch, serta berkas dan baris penjadwal GPU milik Linux, berada di bawah Lisensi MIT ([LICENSE-MIT](LICENSE-MIT)). Begitu pula header Vulkan di `vram/include`.

Pengenal lisensi [SPDX](https://spdx.dev) untuk patch ini adalah `GPL-2.0-only AND MIT`. Driver atau penjadwal yang dibangun dengan flow berisi kedua bagian itu, dan harus diteruskan di bawah GPL. Lihat [COPYRIGHT.md](COPYRIGHT.md) untuk rinciannya.

GPL adalah lisensi [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19), yang menjadi asal kode flow. Kode untuk memori video berasal dari multi-gen LRU milik Linux, yang berada di bawah lisensi yang sama. Bentuk skor kekritisan latensinya sama dengan yang ada di [scx_lavd](https://github.com/sched-ext/scx/tree/main/scheds/rust/scx_lavd).

Kontribusi diterima di bawah lisensi yang sama dengan bagian yang diubahnya. Lihat [CONTRIBUTING.md](CONTRIBUTING.md) untuk cara berkontribusi.

Proyek ini tidak berafiliasi dengan NVIDIA maupun AMD.

# Dev setup (Windows)

Everything needed to work on this repo on a fresh PC: firmware (gate controller and
LoRa remote/relay), host unit tests, and the 3D-printed case scripts.

## 1. Get the repo

Keep the same path, `C:\orbit\git_repos\gate-controller`: Claude Code keys its project
memory on the folder path.

```powershell
winget install Git.Git GitHub.cli
mkdir C:\orbit\git_repos; cd C:\orbit\git_repos
git clone https://github.com/vamsikurre/gate-controller.git
cd gate-controller; git checkout lora-remote
gh auth login
```

Or copy the folder over as-is. The `build*` folders under `firmware/` and `lora/` can be
skipped; they are rebuilt.

## 2. Claude Code and its memory

Install Claude Code and sign in. Then copy this folder from the old PC to the same place
on the new one, so it remembers the project:

```
%USERPROFILE%\.claude\projects\C--orbit-git-repos-gate-controller\
```

## 3. ESP-IDF: v5.4.5 for `firmware/`, v6.1.1 for `lora/`

Install both with Espressif's **ESP-IDF Windows Installer** (dl.espressif.com/dl/esp-idf/),
to `C:\esp\v5.4.5\esp-idf` and `C:\esp\v6.1.1\esp-idf`. Each brings its own Python
venv, CMake, Ninja and toolchains, side by side.

- `firmware/` (gate controller, `esp32`, RainMaker): **v5.4.5**. The live gates run it;
  move it only with an OTA test plan.
  **Planned:** move to v6.1.1 when the gate boards can be reached with a USB cable, so the
  bootloader is reflashed too (an OTA only replaces the app). Trial build 2026-12-05: clean,
  0 warnings, IRAM 99.6% -> 91.8% (10.7 KB free), image 1.65 MB (10% of the slot free),
  esp_rainmaker 1.17.1 unchanged. Not yet run on hardware.
- `lora/` (remote and relay, `esp32s3`): **v6.1.1**. RadioLib 7.4.0 and espressif/qrcode
  are fetched by the component manager on the first build.

Use one ESP-IDF per shell. `export.ps1` uses whatever `python` is first on PATH and looks
for that version's venv (`%USERPROFILE%\.espressif\python_env\idfX.Y_py3.XX_env`). If a
newer Python was installed later, it fails with *ESP-IDF Python virtual environment ...
not found*: point it at the venv the installer made (check the folder names):

```powershell
# gate controller
$env:IDF_PYTHON_ENV_PATH = "$env:USERPROFILE\.espressif\python_env\idf5.4_py3.13_env"
$env:PATH = "$env:IDF_PYTHON_ENV_PATH\Scripts;$env:PATH"
C:\esp\v5.4.5\esp-idf\export.ps1
cd firmware
idf.py build
```

```powershell
# LoRa remote / relay (new shell)
$env:IDF_PYTHON_ENV_PATH = "$env:USERPROFILE\.espressif\python_env\idf6.1_py3.14_env"
$env:PATH = "$env:IDF_PYTHON_ENV_PATH\Scripts;$env:PATH"
C:\esp\v6.1.1\esp-idf\export.ps1
cd lora
idf.py -B build_relay  -D SDKCONFIG=build_relay/sdkconfig  -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.relay"  build
idf.py -B build_remote -D SDKCONFIG=build_remote/sdkconfig -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.remote" build
```

A build folder belongs to one ESP-IDF version: after switching, delete `build_*` (and
`managed_components/` if a component complains) and build again.

The gate controller's IRAM is about 99.6% full (`idf.py size`). If a build fails
with *region `iram0_0_seg' overflowed*, the next thing to give up is
`CONFIG_ESP_WIFI_RX_IRAM_OPT` in `firmware/sdkconfig.defaults` (about 17 KB).

The XIAO ESP32S3 uses native USB, so no driver is needed. If the gate controller's relay
board shows no COM port, install the CH340 or CP210x driver (whichever chip is on it).

## 4. gcc (host unit tests for `lora/main`)

Install MinGW-w64 (for example `winget install BrechtSanders.WinLibs.POSIX.UCRT`) and put
its `bin` folder on PATH (winget does this, but only for shells opened after the install;
the folder is `%LOCALAPPDATA%\Microsoft\WinGet\Packages\BrechtSanders.WinLibs.POSIX.UCRT_*\mingw64\bin`).
Then, from Git Bash:

```sh
sh lora/test_host/run.sh
```

## 5. Python for the case scripts (`hardware/remote_case/`)

Python 3.13 (`winget install Python.Python.3.13`), in its own venv:

```powershell
py -3.13 -m venv C:\venvs\gate_case
C:\venvs\gate_case\Scripts\pip install trimesh==5.2.1 manifold3d==3.5.5 shapely==2.2.0 mapbox_earcut==2.1.0 numpy==2.5.5 pymeshlab==2025.7.post1 embreex==4.4.0.post1 rtree==1.4.1 scipy==1.18.1 matplotlib==3.11.2 pymeshfix==0.18.1 networkx==3.7
```

- `embreex` makes ray casting about 100x faster (renders and probes take seconds).
- `pymeshfix` is only for `repair_lid.py`.
- `lora/tools/mock_gate.py` needs only the standard library.

Check that it works. The last line of `check_fit.py` must be `ALL FITS OK`:

```powershell
cd hardware\remote_case
C:\venvs\gate_case\Scripts\python make_case.py
C:\venvs\gate_case\Scripts\python make_holder.py
C:\venvs\gate_case\Scripts\python check_fit.py
```

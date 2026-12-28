<p align="center"><img src="assets/logo.png" width="160" alt="어린이zip 캐릭터"></p>

# 어린이zip · EoriniZip 0.5.14

Windows Win32 / macOS AppKit과 C++17 공통 코어로 만드는 무료 네이티브 압축 프로그램입니다.

**0.5.14 릴리즈입니다. 번들된 `unalz`·`unegg` 코덱을 업스트림 0.3.0으로 업데이트해 파싱·압축 해제 보안 및 안정성을 강화했습니다.**

## 다운로드

| 운영체제 | 설치 파일 |
| --- | --- |
| Windows x64 (최신 릴리즈) | [최신 설치 프로그램 / 포터블 ZIP (GitHub Releases)](https://github.com/sjhdeux0114/EoriniZip/releases/latest) |
| Mac Apple Silicon (M1 이상, v0.5.1) | [arm64 DMG](https://github.com/sjhdeux0114/EoriniZip/releases/download/v0.5.1/EoriniZip-0.5.1-macos-arm64.dmg) |
| Mac Intel (v0.5.1) | [x86_64 DMG](https://github.com/sjhdeux0114/EoriniZip/releases/download/v0.5.1/EoriniZip-0.5.1-macos-x86_64.dmg) |

Mac은 macOS 13 이상을 배포 대상으로 빌드했습니다. DMG에서 앱을 `Applications`로 옮겨 설치합니다. [전체 릴리즈·ZIP·체크섬 기록](https://github.com/sjhdeux0114/EoriniZip/releases)을 확인하세요. Mac은 ad-hoc 서명이며 Apple 공증은 없습니다.

## 업데이트 내역

### 0.5.14 ([상세 기록](docs/release-0.5.14.md))
- **`unalz` 코덱 0.3.0 업데이트 (`c6e10fea`)**: CP949 파일명 제어문자 제거, DEFLATE/bzip2 스트림 경계·종료 검증 강화, 멀티볼륨 오프셋 포화 연산, 압축 해제 경로·심볼릭 링크·출력 크기 검증 강화 및 `--eorinizip-list` 호환 패치 유지.
- **`unegg` 코덱 0.3.0 업데이트 (`5dd2e3bc`)**: EGG 아카이브 파싱·경로·POSIX mtime 처리 강화, 압축 해제기 엄격한 EOS/메모리 제한 검증, 심볼릭 링크 탈출 방지, `libazo 0.1.3` 반영 및 `--eorinizip-list` 호환 패치 유지.
- **클라이언트 자동 업데이트 안내**: 프로그램 시작·종료 시 GitHub Releases 최신 버전 확인 → 확인창 표시 → 확인 클릭 시 8스트림 병렬 다운로드 및 무인 설치 기능(0.5.11~0.5.13에 이미 구현)이 기본 활성화되어 있습니다.

### 0.5.13 ([상세 기록](docs/release-0.5.13.md))
- **탐색기 셸 DLL 잠금 오류 해결**: 업그레이드 중 `explorer.exe`에 로드된 이전 `EoriniZipShell_v051.dll` / `EoriniZipModernShell_v051.dll`을 `.old.*`로 이름 변경한 뒤 새 DLL을 설치하도록 개선하여 `DeleteFile 실패(코드 5)` 오류 없이 업그레이드됩니다.

### 0.5.12 ([상세 기록](docs/release-0.5.12.md))
- **FocusOnCrypt(`.fef` / `.eee`) 복호화 지원**: Windows CNG(`bcrypt.dll`) / macOS `CommonCrypto` 기반 네이티브 FEF 복호화 엔진을 추가해 4 GiB 이상 대용량 파일의 스트리밍 복호화, HMAC-SHA256 무결성 검증, `fef:mft` 원본 수정 시각 복원을 지원합니다.
- **UI·탐색기 통합**: 열기·드래그 앤 드롭·도구 메뉴·Windows 탐색기 우클릭 메뉴 및 파일 연결에 `.fef` / `.eee`를 추가했습니다.

### 0.5.11 ([상세 기록](docs/release-0.5.11.md))
- **자동 업데이트(시작·종료·수동 확인)**: 프로그램 시작 및 종료 시 GitHub Releases의 최신 버전을 확인하고, 새 버전이 있으면 확인 메시지 박스를 표시해 사용자가 **확인**을 누르면 자동으로 다운로드 및 설치를 진행합니다.
- **8스트림 병렬 고속 다운로드**: WinHTTP 기반 8개 병렬 HTTP Range 스트림으로 업데이트 파일을 빠르게 다운로드하며(미지원 시 단일 스트림 자동 폴백), 실시간 진행률·속도(MB/s) 표시와 즉시 취소를 지원합니다.
- **종료 후 설치 누락 방지**: 독립 런처(`wscript.exe` → 숨김 PowerShell)와 `EoriniZip.exe` 파일 잠금 해제 대기 로직을 적용해 Inno Setup 무인 업그레이드(`/VERYSILENT`)와 포터블 ZIP 교체가 안정적으로 완료됩니다. 무인 설치 실패 시 대화형 설치 프로그램으로 자동 폴백하며 `SHA256SUMS` 무결성 검증을 수행합니다.
- **문서 복구**: 깨져 있던 `README.md`의 UTF-8 인코딩을 복구하고 전체 버전 업데이트 내역을 정리했습니다.

### 0.5.10 ([상세 기록](docs/release-0.5.10.md))
- 번들된 **7-Zip** 엔진 및 소스 아카이브를 **26.06**으로 업데이트했습니다(CAB LZX 디코더 힙 아웃오브바운드 쓰기 취약점 CVE-2026-125742 등 보안 패치 포함).

### 0.5.9 ([상세 기록](docs/release-0.5.9.md))
- 압축 파일 내부에서 원하는 폴더나 선택한 파일만 바로 해제할 수 있는 툴바 **선택 풀기** 버튼 및 `Ctrl+Shift+E` 단축키를 추가했습니다.
- 왼쪽 폴더 트리 및 오른쪽 파일 목록에서 우클릭 컨텍스트 메뉴(**이 폴더만 압축 풀기...**, **선택한 항목 풀기...**, **현재 폴더만 압축 풀기...**, **전체 압축 풀기...**)를 지원합니다.

### 0.5.8 ([상세 기록](docs/release-0.5.8.md))
- 임시 폴더나 결과 파일 경로가 압축 대상 폴더와 다른 드라이브(`C:` / `D:` 등)에 있을 때 발생하던 경로 검사 오류를 수정했습니다.

### 0.5.7 ([상세 기록](docs/release-0.5.7.md))
- 다운로드한 압축 파일을 풀 때 출처 정보(`Zone.Identifier`)를 복사한 뒤에도 원본 파일의 수정·생성 시각을 보존하고, 빈 EGG 항목의 수정 시각을 복원합니다.

### 0.5.6 ([상세 기록](docs/release-0.5.6.md))
- Windows 설치 프로그램이 기존 사용자 설치본(정식판·테스트판)을 먼저 안전하게 제거한 뒤 새 버전을 설치하도록 개선했습니다(기본 설치 경로 `%LOCALAPPDATA%\Programs\EoriniZip`).

### 0.5.5 ([상세 기록](docs/release-0.5.5.md))
- 탐색기 우클릭 메뉴 DLL의 SHA-256을 비교해 동일한 DLL은 교체하지 않도록 개선하여 업그레이드 중 `DeleteFile 실패(코드 5)` 오류를 해결했습니다.

### 0.5.4
- 20 GiB 이상 대용량 압축 파일 해제를 지원하고 해제 전 대상 드라이브의 여유 공간을 확인합니다.

### 0.5.3
- 압축 생성·진행·비밀번호 대화상자를 컴팩트한 모던 UI로 개편하고 리소스/소스 UTF-8 인코딩을 정리했습니다.

### 0.5.2
- 멀티코어 압축 성능을 개선하고 플랫 모던 UI를 적용했으며, 버튼 잔상 문제와 Windows 11 메뉴 등록 실패 경고를 정리했습니다.

### 0.5.1 ([상세 기록](docs/release-0.5.1.md))
- Windows 11 첫 우클릭 메뉴(sparse MSIX), macOS NFD → NFC 한글 파일명 정규화, 클립보드 복사/붙여넣기, 외부 텍스트 편집, ZIP 설명 편집, 암호 관리자/후보 복구, ZIP 중앙 디렉터리 복구, Microsoft Defender 검사, macOS(arm64/x86_64) 패키지를 추가했습니다.

### 0.5.0 ([상세 기록](docs/release-0.5.md))
- 최초 네이티브 Windows x64 릴리즈(ZIP/7Z/TAR/ZPAQ 생성·해제, RAR/ALZ/EGG 해제, EasyCrypt 2.4 복호화).

## 압축과 파일명

- ZIP / 7Z / TAR / ZPAQ 생성·목록·해제·검사. ZIP AES-256, 7Z 파일명 암호화, ZIP/7Z 분할 생성.
- GZIP / BZIP2 / XZ 단일 파일 압축. 폴더는 먼저 TAR로 저장합니다. WIM 비압축 저장, Windows용 7Z SFX 자체 해제 EXE 생성(비분할 7Z)을 지원합니다.
- 폴더 하나의 내용으로 비부팅 ISO 생성. Windows는 IMAPI2FS로 ISO9660/Joliet/UDF를 기록하며 macOS는 시스템 `hdiutil`을 사용합니다.
- RAR / ALZ / EGG 읽기·해제, EasyCrypt 2.4 및 FocusOnCrypt(`.fef` / `.eee`) 복호화. 전용 Rust ALZ/EGG 코덱과 ZPAQ 엔진 포함. RAR·ALZ·EGG 생성과 AESLocker는 지원하지 않습니다.
- **macOS의 NFD 한글 이름을 해제 결과에서 NFC로 조합합니다.** 원래 내부 이름은 엔진 선택·수정에 사용하고 Windows 목록·트리는 조합한 이름을 표시합니다. 악센트 문자도 정규화하며 정규화·대소문자 비교 후 충돌하는 이름은 거부합니다.
- 기존 파일은 보존합니다. 같은 파일은 `(1)`, `(2)`를 붙이고 폴더 충돌은 폴더 전체를 새 이름으로 저장합니다. 선택 해제, 알아서 풀기, 각각 압축/해제를 지원합니다.

## Windows 기능

- Windows 11 첫 우클릭의 **어린이zip** 하위 메뉴: 열기, 압축하기, ZIP 바로 압축, 각각 압축, 여기에 풀기, 알아서 풀기, 새 폴더에 풀기, 각각 풀기, ZIP 목록 미리보기. 선택에 맞는 명령만 표시하며 클래식 메뉴도 제공합니다.
- 단일 ZIP/7Z 내부 파일 추가·삭제·이름 변경. 사본에서 수정·검사한 뒤 교체하며 원본이 다른 프로그램에서 변경되면 중단합니다.
- 이미지·텍스트 내장 미리보기. 실행 파일은 실행하지 않습니다. 텍스트 하나(32 MiB 이하)를 메모장으로 편집한 뒤 저장·닫고 명시적으로 반영할 수 있습니다. 내부 경로와 암호화를 유지합니다.
- 선택 파일/폴더를 클립보드로 복사하여 탐색기에 붙여넣기. 임시 파일은 **어린이zip을 열어 둔 동안** 유효하며 종료 시 정리합니다. 탐색기에서 복사한 일반 파일을 ZIP/7Z 최상위에 붙여넣을 수 있습니다. 폴더 붙여넣기는 지원하지 않습니다.
- 단일 ZIP 설명 읽기·편집: UTF-8 65,535바이트까지. **설명은 암호화되지 않습니다.**
- 현재 압축 파일의 암호를 Windows 자격 증명 관리자에 명시적으로 저장·불러오기·삭제. 현재 사용자에게 보관하며 INI 설정·로그에는 포함하지 않습니다.
- UTF-8 암호 후보 파일 검사(한 줄에 하나, 최대 10,000개 / 4 MiB). 무결성 검사를 통과한 후보를 찾습니다. 후보에 없는 암호는 복구하지 못합니다.
- ZIP 중앙 디렉터리 재구성: 크기를 가진 완전한 비암호화 store/deflate 항목만 지원합니다. ZIP64·데이터 디스크립터·암호화 ZIP은 제외하며 CRC가 틀리면 결과를 저장하지 않습니다. 원본은 유지합니다.
- Microsoft Defender 사용자 지정 검사. 자동 치료를 요청하지 않으며 검사 오류를 안전 판정으로 표시하지 않습니다. 암호화된 내부 파일은 해제 후 별도 검사가 필요합니다.
- 시작 화면, 폴더 트리, 정렬, 찾기, 최근 파일 10개, 드래그 앤 드롭, 다른 이름으로 복사, 휴지통/영구 삭제, 새 창, 진행 창과 취소.
- 파일 연결 전체 선택/해제, ZIP 코드페이지, UTF-8 이름, 날짜 저장, Thumbs.db 제외, 멀티코어, 다운로드 출처 보존. 글꼴 3종·크기 5단계, 칼럼, 툴바/트리/상태줄, 테마, 임시 폴더, INI 가져오기/내보내기.
- 한국어 / 영어 기본 UI 선택(재시작 후 적용). 일부 상세 안내와 엔진 오류는 한국어로 남을 수 있습니다.
- **시작·종료·수동 자동 업데이트**: GitHub Releases를 조회해 새 버전이 있으면 확인 창을 띄우고, 승인 시 8스트림 병렬 다운로드와 `SHA256SUMS` 무결성 검증(서명 빌드인 경우 동일 서명자 검증 포함) 후 안전하게 자동 설치합니다. 환경 설정 → 고급 설정에서 자동 확인을 켜거나 끌 수 있습니다.

macOS는 공통 코어의 압축·해제·검사와 이름 정규화 및 GitHub Releases 자동 업데이트를 사용합니다. Windows 전용 기능이 Mac UI에도 모두 구현되었다고 표시하지 않습니다.

## 빌드와 검증

Windows: Visual Studio 2022 C++ 도구, Windows SDK, Rust stable. 공식 전체 7-Zip 26.06의 `7z.exe`, `7z.dll`, `7z.sfx`, `License.txt`, `readme.txt`를 `vendor/7zip`에 둡니다. `7za`/`7zr`는 대체하지 못합니다.

```bat
tools\build-windows.cmd
build\core_tests.exe "%CD%\vendor\7zip\7z.exe" third_party
build\split_tests.exe "%CD%\vendor\7zip\7z.exe" third_party tests\fixtures\rar
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tests\update_security_tests.ps1
```

CMake 3.21 이상도 지원합니다.

```sh
cmake -S . -B build-cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-cmake --config Release
ctest --test-dir build-cmake -C Release --output-on-failure
```

macOS에는 Xcode Command Line Tools, Rust와 전체 7zz가 필요합니다. GitHub Actions의 빌드·코어 검사와 별개로 대화형 Mac UI·공증 및 Windows ARM64/PE는 실기기 검증이 필요합니다.

## 설치 파일과 Windows 11 메뉴

첫 메뉴에는 DLL/레지스트리 외에 패키지 ID가 필요합니다. 설치 프로그램은 탐색기 메뉴 옵션을 선택하면 서명된 sparse MSIX를 등록하고 제거 시 등록도 해제합니다. 확장 DLL 이름은 버전별로 구분합니다. 기본 앱 연결은 강제로 바꾸지 않습니다.

```powershell
./tools/package-windows.ps1 -BuildDirectory build -Destination dist/EoriniZip-0.5.14
./tools/build-context-menu-package.ps1 -Directory dist/EoriniZip-0.5.14 -CertificateThumbprint <인증서 지문>
& '<Inno Setup 6 경로>/ISCC.exe' /DPackageDirectory=C:\work\eorinizip\dist\EoriniZip-0.5.14 packaging/installer/EoriniZip.iss
```

인증서 Subject는 Publisher인 `CN=EoriniZip`과 일치해야 합니다. 일반 배포에는 신뢰된 코드 서명 인증서가 필요합니다. 이미 서명한 외부 MSIX는 패키징의 `-SignedContextMenuPackage`로 포함할 수 있습니다. **개인 키는 설치 파일·저장소에 포함하지 않습니다.**

`THIRD_PARTY_NOTICES.txt`와 각 `third_party` 하위 라이선스를 확인하세요. ALZ/EGG는 MIT 구현, EasyCrypt는 MIT easycrab 기반, ZPAQ는 public-domain/Unlicense와 MIT 부분을 사용합니다. 배포 패키지에 Rust 의존성 고지와 7-Zip 라이선스를 포함합니다. 프로젝트 자체 재사용 라이선스는 아직 지정하지 않았습니다.

## Mac 앱 패키지

macOS 13 이상용 Apple Silicon(arm64)과 Intel(x86_64) 패키지를 각각 빌드합니다. `EoriniZip.app` 안에 공식 7zz와 ALZ/EGG/ZPAQ/EasyCrypt 코덱·라이선스를 포함하므로 Homebrew나 엔진 수동 연결이 필요하지 않습니다. DMG를 열고 앱을 `Applications`로 드래그해 설치합니다.

Mac에서 재현:

```sh
export MACOSX_DEPLOYMENT_TARGET=13.0
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0
cmake --build build --parallel 3
ctest --test-dir build --output-on-failure
python3 tools/package-macos.py --arch "$(uname -m)"
```

먼저 `vendor/7zip`에 공식 Mac용 `7zz`, `License.txt`, `readme.txt`, `7z2606-src.tar.xz`를 준비합니다. `.github/workflows/macos-package.yml`에서 두 CPU의 빌드·통합 검사·패키징·앱 서명 검증을 실행합니다. 패키징은 포함한 엔진과 코덱으로 통합 검사를 다시 실행하고 DMG 무결성도 확인합니다.

현재 Mac 배포물은 ad-hoc 서명된 개발 빌드입니다. Apple Developer ID 서명·공증을 완료한 일반 배포판은 아니며, 실제 Mac 대화형 UI 전체 검증은 별도입니다.

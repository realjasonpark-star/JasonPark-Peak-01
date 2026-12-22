# 🎛️ JasonPark Peak-01 — Feelghood Edition (순간 볼륨 제어기 / Transient Volume Controller)

앞에서 너무 강하고 뾰족하게 튀어나오는 파형 **그 순간만** 순간적으로 볼륨을 내려주는 **C++20 / JUCE 8 / CMake** 기반 이펙터 플러그인입니다.
컴프레서처럼 소리를 계속 눌러두는 것이 아니라, 미리 보고(Lookahead) 있다가 **스파이크가 도착하는 정확한 순간에** 지정한 폭(`WIDTH`) 동안 지정한 양(`VOLUME DOWN`)만큼 자동으로 볼륨을 낮췄다가 매끄럽게 원래대로 돌아오는 **순간 볼륨 오토메이션 장치**입니다.
윈도우 DAW(VST3)와 독립 실행(Standalone) 앱으로 빌드됩니다.

- 제작: **JasonPark Audio** · 버전 1.0.0 · 제품명 **JasonPark Peak-01**
- 포맷: **VST3 (64비트)** + **Standalone**
- UI: **Feelghood Edition — Antique Gold (EQ-01 톤 매칭)** — `JasonPark EQ-01 Gold Edition`과 한 세트로 보이도록 앤티크 브론즈-샴페인 골드 팔레트(미드 (176,151,97) · 하이라이트 (223,203,158))로 톤 매칭한 브러시드 패널(가로 브러시드 텍스처 + 블랙 육각 소켓 나사 + 다크 리세스드 VU 베젤, 2048×683 소스 → 1280×427 디자인 그리드, 비율 고정 리사이즈 768×256 ~ 2560×854)
- DSP: **64-bit double 엔진** · **8x linear-phase half-band FIR 오버샘플링** · **Discrete Class-A 입력/출력단** · **ISO 226 등청감 보정** (상세는 4.0절)
- 제품 코드: `PRODUCT_NAME "JasonPark Peak-01"`, `PLUGIN_CODE Jpk1`, `PLUGIN_MANUFACTURER_CODE Jprk`, 번들 ID `com.jasonparkaudio.jasonparkpeak01`

> 🖼️ UI 프리뷰(편집기와 같은 좌표·공식으로 렌더): `downloads/jasonpark_peak01_ui_preview_gold_v2.png` (2560×854 = 편집기 1280×427의 2배), EQ-01과 나란히 비교: `downloads/compare_eq01_peak01_gold.png`. (이전 Javry-샴페인 골드 버전: `downloads/jasonpark_peak01_ui_preview_gold.png`, 스틸 버전: `downloads/jasonpark_peak01_ui_preview_v2.png`)
> 미리보기는 기능을 한눈에 보여드리기 위해 **AUTO DETECT 켜짐 + `-6.0 dB` 감쇠가 작동 중인 대표 상태**로 렌더링했습니다 (노브는 기본값 `THRESHOLD -9 dBFS · WIDTH 150 ms · VOLUME DOWN 6 dB`, VU 바늘 -2.2 VU, 입력 피크 -3.0 dBFS). 같은 편집기 코드가 이 상태에서 그대로 이 그림을 그립니다.
>
> **Gold 리스킨 (v2 기능은 100% 유지)**
> - 패널 메탈을 `JasonPark EQ-01 Gold Edition`의 앤티크 브론즈-샴페인 골드 톤(중앙값 RGB (176,151,97) · 하이라이트 (223,203,158) · 섀도 (118,96,57) — EQ-01 금속 베이스 실측과 동일)으로 톤 매칭하고, 블랙 육각 소켓 나사 6개와 VU 미터 주변의 어두운 리세스 음영을 추가했습니다.
> - 감쇠 미터(`GAIN REDUCTION / INPUT PEAK`)의 테두리 베젤도 EQ-01 골드 팔레트의 앤티크 골드 그라데이션(`#ecdbb4 → #b19866 → #7a623a → #4c391c`)으로 맞췄습니다.
> - `IN` / `AUTO DETECT` 크롬 실버 클릭 전용 토글, `VOLUME DOWN` 0.5 dB 촘촘한 눈금(`2` 빨강), `THRESHOLD` `-6` 빨강, `ACTIVE` · `GAIN REDUCTION` 잔광, VU 미터, 자필 사인·로고는 그대로입니다.
> - `IN` / `AUTO DETECT` 토글: 빨간 볼 팁 → **은색(크롬 실버) 레버·볼**, 마우스를 올려도 각도·색·하이라이트가 전혀 변하지 않고 **클릭으로만 ON/OFF**.
> - `VOLUME DOWN` 눈금: **0.5 dB 단위 25틱**(0, 0.5, 1, … 12)로 촘촘하게, 정수 13개는 긴 틱 + 숫자 `0~12`, **`2 dB` 눈금과 숫자 `2`를 빨간색** 강조 (`0`은 일반 먹색).
> - `THRESHOLD` 눈금: **`-6 dBFS` 숫자와 틱을 빨간색** 강조.
> - `ACTIVE` LED: 감쇠가 끝나면 약 130 ms 홀드 후 지수 곡선으로 약 350~400 ms에 걸쳐 부드럽게 소등.
> - `GAIN REDUCTION` 표시(바 + 숫자): 피크는 즉시 상승, 감쇠가 끝나면 약 120 ms 홀드 후 0 dB까지 부드럽게 하강.

---

## 1. 개념 — "그 부분만 순간적으로 낮추는" 볼륨 제어기

재선님이 잡아 주신 예시 그대로 동작합니다.

> 다른 파형이 **-9 ~ -12 dBFS** 사이인데, 한 부분만 **-3 dBFS**로 확 올라오면 그 부분만 제어.
> `WIDTH` 노브로 **얼마 동안** 내릴지를, `VOLUME DOWN` 노브로 **얼마만큼** 내릴지를 정합니다.

- **THRESHOLD = -9 dBFS, WIDTH = 150 ms, VOLUME DOWN = 6 dB**
  → 배경(-10 dBFS 부근)은 그대로 통과하고, `-3 dBFS` 스파이크가 튀어오른 순간 **딱 그 구간만 약 `-9 dBFS`**로 내려갔다가(12 ms S-커브로 미리 내려가고, 150 ms 유지, 12 ms S-커브로 복귀) 주변 배경으로 자연스럽게 돌아옵니다.
- 초과량 비례(컴프레서 비율)가 아니라 **`VOLUME DOWN`에 정한 dB만큼 확실히** 내려갑니다. `0 dB`면 통과, `12 dB`면 그 순간만 -12 dB.
- `WIDTH = 0 ms`(또는 `VOLUME DOWN = 0 dB`, 또는 `IN` OFF)이면 **완전 바이패스**입니다. (바이패스에서도 12 ms Lookahead 딜레이는 그대로 유지되어 레이턴시가 변하지 않습니다.)

---

## 2. 패널 구성 (1280 × 427)

```
┌────────────────────────────────────────────────────────────────────────────────────────────────────────────┐
│ [엠블럼]   THRESHOLD        WIDTH          VOLUME DOWN                     ┌────────────────────────────┐ │
│  JasonPark  (-24~0 dBFS)   (0~1000 ms)     (0~12 dB)                      │      앰버 아날로그 VU      │ │
│  Peak-01      ●          (√ 다이얼)          ●                            │      -20 ~ +3 VU          │ │
│  TRANSIENT…                                     ┌──────────────────────┐  │   0 VU = -18 dBFS         │ │
│  FEELGHOOD EDITION                              │ GAIN REDUCTION -6.0 dB│  └────────────────────────────┘ │
│  [자필 사인]  IN          AUTO DETECT   ACTIVE   │ ▮▮▮▮▮▮▮▮▮▮▮▮▯▯▯▯▯▯▯▯▯▯▯▯│  ┌────────────────────────────┐ │
│               ● 토글       ● 토글  ●LED  ●LED    │ 0  2  4  6  8  10  12 │  │ GAIN REDUCTION   -6.0 dB   │ │
│             🔴 램프         (ON/OFF)  (감쇠중)    │ INPUT PEAK      -3.0 dBFS│ │ ▮▮▮▮▮▮▮▮▮▮▮▮▯▯▯▯▯▯▯▯▯▯▯▯│ │
│                                                  └──────────────────────┘  │ 0  2  4  6  8  10  12      │ │
│                            PURE VOLUME AUTOMATION · LOOKAHEAD 12 ms        │ INPUT PEAK        -3.0 dBFS│ │
│                                        PEAK & SPIKE DEFLECTION              └────────────────────────────┘ │
│                                        0 VU = -18 dBFS · LOOKAHEAD 12 ms                                   │
└────────────────────────────────────────────────────────────────────────────────────────────────────────────┘
```

| 패널 컨트롤 | 종류 | 기능 | 연결 파라미터 |
| --- | --- | --- | --- |
| `IN` | 실버 크롬 메탈 토글 스위치 (사진 레버, 클릭으로만 ON/OFF) | **위 = ON(작동)**, 아래 = OFF(바이패스). OFF여도 12 ms 딜레이는 유지 | `bypass` (반대 동작) |
| 주얼 램프 | 파일럿 램프 (크롬 베젤 + 빨간 주얼) | IN이 ON일 때 붉게 발광, 바이패스 시 어두운 유리 | – |
| `THRESHOLD` | 노브 (-24 ~ 0 dBFS, `-6` 빨간 눈금) | **수동 모드**: 이 레벨(dBFS, 순시 피크)을 넘으면 트리거. **AUTO ON**: 최소 피크 안전선(하한) | `threshold` |
| `WIDTH` | 노브 (0 ~ 1000 ms, **√ 다이얼 테이퍼**) | 스파이크를 감싸는 **볼륨 감소 유지 폭**. 0 ms = 바이패스. 짧은 시간(0~200 ms)에 다이얼 이동량을 더 배분 | `width` |
| `VOLUME DOWN` | 노브 (0 ~ 12 dB, **0.5 dB 단위 25틱**, `2` 빨간 눈금) | 트리거 시 **확실히 내려주는 양**. 0 dB = 바이패스 | `volumeDown` |
| `AUTO DETECT` | 실버 크롬 메탈 토글 스위치 (사진 레버, 클릭으로만 ON/OFF) + 초록 LED | **위 = ON**: 배경보다 +5 dB 이상 갑자기 튀는 스파이크를 자동 감지. 아래 = OFF(수동 THRESHOLD 모드). LED 초록 점등 = ON | `autoDetect` |
| `ACTIVE` | 앰버 LED (홀드 + 부드러운 잔광 소등) | 지금 볼륨을 줄이고 있는 중(어택/유지/릴리즈)이면 즉시 앰버 점등. 감쇠가 끝나면 약 130 ms 홀드 후 약 350~400 ms에 걸쳐 서서히 꺼짐 | – |
| VU 미터 | 아날로그 바늘 (0 VU = -18 dBFS, 300 ms 탄도) | 최종 출력 기준 교정 VU (-20 ~ +3 VU). EQ-01과 동일한 실측 눈금 보간 테이블 | – |
| GAIN REDUCTION 미터 | 24세그먼트 앰버 바 (0 ~ 12 dB, 0.5 dB/칸) + 디지털 표시 | 현재(마지막 블록 최대) 감쇠량(dB)과 입력 피크(dBFS)를 숫자로 표시 | – |

노브는 모두 **더블클릭**하면 기본값(THRESHOLD `-9 dBFS`, WIDTH `150 ms`, VOLUME DOWN `6 dB`)으로 돌아갑니다.
`WIDTH` 노브는 **2차(√) 다이얼 테이퍼**를 사용합니다: 다이얼 비율 `t = √(ms / 1000)`. 그래서 인쇄 눈금 `0, 50, 100, 200, 350, 500, 750, 1000 ms`가 다이얼 전체에 자연스럽게 퍼지고, 실제로 손이 많이 가는 0~200 ms 구간을 세밀하게 맞출 수 있습니다.

---

## 3. 파라미터 목록 (오토메이션 ID)

| 패널 표시 | 파라미터 이름 | ID | 종류 | 범위 | 기본값 | 비고 |
| --- | --- | --- | --- | --- | --- | --- |
| IN (OFF 시) | Bypass | `bypass` | 불리언 | 꺼짐/켜짐 | 꺼짐 | 꺼짐 = IN ON(작동) |
| AUTO DETECT | Auto Detect | `autoDetect` | 불리언 | 꺼짐/켜짐 | 꺼짐 | 꺼짐 = 수동 THRESHOLD 모드 |
| THRESHOLD | Threshold | `threshold` | 실수 | -24 ~ 0 dBFS (0.1 단위) | -9.0 dBFS | 순시 피크 레벨 비교 |
| WIDTH | Width | `width` | 실수 | 0 ~ 1000 ms (1 ms 단위) | 150 ms | ≤ 0.5 ms = 바이패스 |
| VOLUME DOWN | Volume Down | `volumeDown` | 실수 | 0 ~ 12 dB (0.1 단위) | 6.0 dB | ≤ 0.05 dB = 바이패스 |

모든 파라미터는 APVTS에 저장되어 DAW 오토메이션과 프리셋 저장/복원이 그대로 됩니다.

---

## 4. 신호 처리 구조 (DSP)

### 4.0 DSP 엔진 v3 — 64-bit double · 8x OS · Discrete Class-A · ISO 226

핵심 동작(12 ms Lookahead + 코사인 S-커브 엔벨로프, AUTO DETECT, THRESHOLD, WIDTH, VOLUME DOWN, `0 VU = -18 dBFS`)은 그대로이번에 내부 엔진을 마스터링급으로 업그레이드했습니다. 모든 계산은 `PeakDsp.h`의 **64-bit `double`** 로 처리하고 출력 직전에만 `float`로 변환합니다(딜레이 라인, 검출기, 엔벨로프, 필터, 오버샘플링, VU 미터 포함).

| 항목 | 구현 |
| --- | --- |
| 오버샘플링 | **8x linear-phase half-band FIR** — 3단 대칭 Type-I half-band(257탭, Kaiser β=10.5, 스톱밴드 **−107.5 dB**, 통과대역 리플 0.00003 dB). 44.1/48 kHz 호스트 → 내부 352.8/384 kHz (88.2/96k → 4x, 176.4/192k → 2x, 352.8k+ → 1x) |
| 총 레이턴시 | Lookahead 576 + OS 224 = **800 샘플 @ 48 kHz (16.667 ms)** — `setLatencySamples()`로 정확 보고 (44.1k 753 샘플 17.075 ms, 96k 1344 샘플). 바이패스에서도 동일 |
| Discrete Class-A 입력단 | 비대칭 tanh 트랜스컨덕턴스 `y = (tanh(a·x + b) − tanh(b))·cosh²(b)/a`, a=0.066, b=0.0319 |
| Discrete Class-A 출력단 | **C² 연속** 비대칭 smooth-knee (+ 0.801→1.827, − 1.098→1.656) — 값·기울기·곡률이 니(knee) 양끝에서 일치, 하드 클리핑 없음 |
| 프리/디엠퍼시스 | 정확 역수 쌍: Low shelf +0.85 dB @ 160 Hz, Bell +1.5 dB @ 3.4 kHz Q 0.9, High shelf +2.0 dB @ 7 kHz — 소신호 응답 0.000 dB, 고차 배음만 부드럽게 억제 |
| DC 블로커 | 2.5 Hz 1차 TPT 하이패스 (내부 레이트) |
| L/R 공차 | 채널 레벨 ±0.02 dB (L +0.02 / R −0.02), 바이어스 ±2 % 미세 편차 |
| ISO 226 등청감 보정 | ISO 226:2003 평균 감도 곡선(60/70/80 phon 평균, 20 Hz–10 kHz, 29밴드 rms 0.40 dB, 1 kHz = 0.00 dB) 6섹션 가중 필터 + 느린 음량 서보(파워 τ 300 ms, 게인 τ 80 ms). 측정측에서 순간 감쇠 게인을 나눠(duck-free) **회로 통과단의 체감 음량 편차만 보정**하며, Volume Down 감쇠는 절대 상쇄하지 않습니다 |

검증 결과 (`tests/dsp_test.cpp`, 102 checks ALL PASS · Zig Clang 22, `-std=c++20 -O2 -Wall -Wextra` 경고 0):
- 회귀: VU 교정, 비트 단위 바이패스(WIDTH 0 / VOLUME DOWN 0 / bypass), 수동 THRESHOLD(스파이크 −3→−9 dBFS, 174 ms 윈도우), AUTO DETECT, 리트리거, 모노 — 전부 PASS
- 0 dBFS 1 kHz **THD 0.1622 %**: H2 −56.89 / H3 −63.69 / H4 −71.42 / H5 −73.46 / H6 −76.21 dBc (H2>H3>H4>H5>H6>H7 완만한 테이퍼) · −6 dBFS THD 0.0516 %
- **15 kHz 0 dBFS 에일리어싱**: 최악 −113.80 dBc @ 6 kHz (96 dB 이상 억제 ✓; OS 없는 호스트레이트 기준 −64.95 dBc 대비 48.9 dB 개선)
- **ISO 226 정적 편차** +0.020 dB (100 Hz / 1 kHz / 4 kHz / 8 kHz) · 덕킹 중 서보 변동 ≤ 0.037 dB (Volume Down 미상쇄 확인)
- DC 차단(2.5 Hz), ±0.02 dB L/R 공차, 8개 호스트 레이트의 임펄스 피크 = 보고 레이턴시 일치

```
입력(드라이) ──┬─► 순시 피크 검출: max(|L|,|R|) 의 10 ms 슬라이딩 최대값 ─► 피크 레벨(dBFS)
               │        │
               │        ├─ 수동 모드 : 피크 > THRESHOLD ?
               │        └─ 자동 모드 : (피크 ≥ THRESHOLD) 그리고 (피크 - 배경 ≥ +5 dB) ?
               │                 │  상승 에지(rising edge) = 트리거
               │                 ▼
               │        엔벨로프: 12 ms 상승 S-커브(0→1) → WIDTH 동안 1.0 유지 → 12 ms 하강 S-커브(1→0)
               │                 │
               └─► Lookahead 딜레이 라인 (12 ms) ─► × gain (= 10^(-(VOLUME DOWN × 엔벨로프)/20)) ─► 출력
                                                                                                 │
                                                                              VU 미터 (0 VU = -18 dBFS, 300 ms)
```

### 4.1 Lookahead (미리 보고 내리기)

- 입력을 **12 ms**(`kLookaheadMs = 12.0`) 지연 버퍼에 담아 두고, 감지 회로는 **지연 전 드라이 신호**를 봅니다.
- 스파이크가 문턱을 넘는 **첫 샘플**에서 트리거되면, 그 순간부터 12 ms 동안 코사인 S-커브로 목표 감쇠량까지 미리 내려둡니다. 딜레이 라인에서 스파이크가 빠져나오는 정확한 순간(트리거 + 12 ms)에 이미 **최대 감쇠 상태**이므로, 컴프레서처럼 어택이 뚫리거나 파형이 찌그러지는 일이 없습니다. 순수한 **볼륨 오토메이션**입니다.
- 총 지연 샘플 수(12 ms Lookahead 576 + 8x OS 224 = **800 샘플 @ 48 kHz**)는 `prepareToPlay()`에서 `setLatencySamples()`로 DAW에 정확히 보고되어 자동 지연 보상(PDC)됩니다. (44.1 kHz 753 샘플 = 17.075 ms)
- **바이패스 / WIDTH 0 / VOLUME DOWN 0 에서도 경로는 항상 같은 지연을 유지합니다.** 그래서 어떤 상태에서도 레이턴시가 일정하고, 바이패스 시에는 지연된 입력이 **비트 단위 그대로(bit-exact)** 통과합니다.

### 4.2 감지 로직

- **순시/초단기 피크 레벨**: `p[n] = max(|L[n]|, |R[n]|)` 의 최근 **10 ms 슬라이딩 최대값**을 모노토닉 디큐 O(1)로 유지합니다. 사인파의 피크가 계단처럼 흔들리지 않고 정확한 피크 진폭(dBFS)이 나오며, 스파이크가 들어오는 즉시 반응합니다.
- **수동 Threshold 모드 (`autoDetect = OFF`)**: `피크 dBFS > threshold` 이면 트리거. (예: 배경 피크 -10 dBFS, 스파이크 피크 -3 dBFS, THRESHOLD -9 dBFS → 스파이크에서만 트리거.) 트리거는 피크가 문턱을 아래에서 위로 넘는 **상승 에지**에서 일어나므로, 문턱 위에 머무는 긴 소리는 윈도우 한 번만 열고 계속 붙잡고 있지 않습니다.
- **자동 감지 모드 (`AUTO DETECT = ON`)**:
  - **배경 추적기**: 순시 피크의 느린 1차 저역 통과(τ = **400 ms**, 선형 진폭 EMA). 시작 직후나 무음을 지나 다시 소리가 들어올 때는 **앞 30 ms를 학습 구간**으로 삼아 그 구간의 최대 피크로 배경을 초기화한 뒤 감지를 시작합니다 (시작하자마자 첫 음을 스파이크로 오인하지 않음).
  - **트리거 조건**: `피크 dBFS ≥ threshold` **그리고** `피크 dBFS − 배경 dBFS ≥ +5 dB`.
    → `threshold`는 **최소 피크 안전선(하한)** 역할을 합니다. 예를 들어 -24 dBFS로 두면 사실상 자동 감지만으로 동작하고, 0 dBFS로 두면 -3 dBFS 스파이크도 건드리지 않습니다.
  - **배경 동결**: 감쇠 윈도우(어택/유지/릴리즈)가 도는 동안에는 배경 추적기를 멈춰 둡니다. 스파이크가 스스로의 기준 레벨을 끌어올리지 못하게 하기 위해서입니다. 윈도우가 끝나면 다시 추적합니다.
  - **상승 에지 트리거**: 같은 방향으로 계속 큰 소리가 이어져도 윈도우가 끝난 뒤 무한정 붙잡고 있지 않습니다. 한 번의 상승(돌발)에 한 번의 감쇠 윈도우가 열리고, 배경이 새 레벨에 적응하면 다시 다음 스파이크를 받을 준비가 됩니다.

### 4.3 게인 감소 커브 (`WIDTH`, `VOLUME DOWN`)

- `bypass == true` 이거나 `widthMs <= 0.5` 이거나 `volumeDownDb <= 0.05` 이면 감쇠 0 dB — **지연된 바이패스**(딜레이 라인은 계속 동작).
- 트리거된 샘플 `n0`부터 (L = 12 ms = 576 샘플 @ 48 kHz, W = `widthMs`, B = 트리거 시점의 VOLUME DOWN):
  - `n0 … n0+L` : 상승 코사인 `0.5 − 0.5·cos(π·t)` (0 → 1)
  - `n0+L … n0+L+W` : **1.0 유지** (스파이크를 `WIDTH` 폭으로 감쌈)
  - `n0+L+W … n0+L+W+L` : 하강 코사인 `0.5 + 0.5·cos(π·t)` (1 → 0)
- 적용 게인: `gain[n] = 10^(− (VOLUME DOWN × 엔벨로프[n]) / 20)` — 초과량 비례 없이 **지정한 dB만큼 확실히** 내려갑니다. `VOLUME DOWN`은 20 ms 스무딩되어 노브를 돌려도 지퍼 노이즈가 없습니다.
- 총 감쇠 윈도우 길이 = `12 ms + WIDTH + 12 ms` (WIDTH 150 ms → 174 ms). 감쇠가 끝나면 정확히 0 dB / Idle로 돌아갑니다.
- **재트리거**: 유지(Hold) 중 새 스파이크 상승 에지가 오면 유지 카운터를 그 시점부터 다시 W만큼 늘립니다. 릴리즈 중 새 스파이크가 오면 **현재 엔벨로프 값에서** 12 ms 동안 매끄럽게 다시 1.0까지 어택합니다(점프 없음).

### 4.4 VU 미터 · 메터링 (EQ-01과 동일)

- **0 VU = -18 dBFS** (SMPTE 기준). 최종 출력 버퍼(딜레이·감쇠 후)의 **L/R 평균 제곱 에너지** `0.5·(L²+R²)` (모노는 `L²`)를 오디오 스레드에서 `tau = 300 ms` 1차 로우패스로 적분한 뒤 `10·log10(ms) + 18`을 VU 값으로 내보냅니다. `-18 dBFS` RMS → `0.0 VU`, `-15 dBFS` → `+3.0 VU`, `-38 dBFS` → `-20.0 VU`.
- 바늘은 EQ-01에서 실측한 인쇄 눈금 보간 테이블(`kVuCurve`: -20, -10, -7, -5, -3, -1, 0, +1, +3 VU)을 그대로 사용합니다.
- 추가로 편집기용 원자적 값 제공: `getGainReductionDb()` (마지막 블록 최대 감쇠량, 0 ~ VOLUME DOWN), `getPeakDbfs()` (10 ms 슬라이딩 최대 입력 피크, dBFS), `getBackgroundDbfs()` (자동 모드 배경 레벨), `isDucking()` (감쇠 윈도우 진행 중), 그리고 EQ-01과 같은 입·출력 RMS/피크 미터.
- 모노/스테레오 입력·출력 레이아웃을 모두 지원하며, 스테레오 처리는 L/R 링크드(같은 감쇠량)입니다.

---

## 5. 프로젝트 구조

```
vst3-peak-01/
├── CMakeLists.txt                  # JUCE 8.0.4 FetchContent + BinaryData(패널/레버/사인) + 선택적 DSP 테스트 타깃
├── build_vst3.bat                  # 윈도우 로컬 원클릭 빌드 스크립트 (VS 2019/2022/2026 감지)
├── ci/build_windows.ps1            # GitHub Actions용 윈도우 빌드 (Visual Studio 18 2026 자동 감지 포함)
├── .github/workflows/build-vst3.yml# GitHub Actions (windows-latest) 자동 빌드 + ZIP 아티팩트
├── README.md
├── Resources/
│   ├── panel_bg.png                # 리터칭된 2048×683 앤티크 브론즈-골드 Peak-01 페이스플레이트 (EQ-01 Gold Edition 톤 매칭) → BinaryData 내장
│   ├── toggle_lever.png            # 크롬 실버 토글 레버 스프라이트 152×152 (피벗 중앙) → 내장
│   └── signature_dark.png          # 재선님 자필 사인 스프라이트 512×301 (투명 배경 잉크) → 내장
├── Source/
│   ├── PeakDsp.h                   # JUCE 없는 순수 C++ DSP 코어 (64-bit double, 8x OS, Class-A, ISO 226, 딜레이/검출/엔벨로프/VU) — 테스트와 공유
│   ├── PluginProcessor.h / .cpp    # APVTS 파라미터, DSP 연결, setLatencySamples(800 @ 48k), 원자적 메터값
│   └── PluginEditor.h  / .cpp      # Feelghood Edition UI: 배경/사인/노브 포인터/토글/램프/LED/VU 바늘/감쇠 미터
└── tests/
    └── dsp_test.cpp                # C++ DSP 수치 검증 (102 checks, JUCE 불필요)
```

---

## 6. 빌드 방법

빌드에는 **Visual Studio의 C++ 빌드 도구(MSVC + Windows SDK)**와 **CMake 3.22 이상**이 필요합니다.
처음 빌드할 때 JUCE 8.0.4를 GitHub에서 자동으로 내려받으므로 인터넷 연결이 필요합니다.

### 방법 A — 윈도우에서 바로 빌드 (`build_vst3.bat`)

1. 이 폴더를 윈도우 PC의 원하는 위치(예: `C:\Dev\vst3-peak-01`)에 풀어 놓습니다.
2. **`build_vst3.bat`을 더블클릭**합니다.
   - `cmake`와 Visual Studio C++ 컴파일러가 있는지 먼저 확인합니다 (vswhere로 Visual Studio 2022 / 2026(18) 등 자동 감지).
   - 없으면 설치 방법을 한글로 안내하고 멈춥니다.
   - 있으면 다음 두 명령을 실행합니다.

     ```bat
     cmake -B build -DCMAKE_BUILD_TYPE=Release
     cmake --build build --config Release --target JasonPark_Peak-01_VST3
     ```

3. 빌드가 끝나면 결과물 경로를 보여 주고 탐색기로 폴더를 열어 줍니다.

   ```
   build\JasonPark_Peak-01_artefacts\Release\VST3\JasonPark Peak-01.vst3
   ```

> 스탠드얼론 앱도 함께 빌드하려면 타깃을 `JasonPark_Peak-01_Standalone`으로 실행하세요
> (`build\JasonPark_Peak-01_artefacts\Release\Standalone\JasonPark Peak-01.exe`).
> DSP 수치 테스트까지 함께: `cmake -B build -DJASONPARK_BUILD_TESTS=ON` → `cmake --build build --target Peak01DspTest` → `build\Peak01DspTest.exe` (또는 `ctest --test-dir build -R Peak01DspTest --output-on-failure`).

### 방법 B — GitHub Actions 자동 빌드 (`.github/workflows/build-vst3.yml`, 원본 보관용)

이 폴더를 GitHub 저장소로 올리면 `push` 할 때마다(또는 **Actions → Run workflow** 수동 실행) `windows-latest` 러너가 `ci/build_windows.ps1`을 실행해 자동으로 빌드합니다.

- 스크립트는 `vswhere`로 설치된 **모든 Visual Studio 인스턴스**를 나열하고, 가장 최신 버전의 주 번호와 같은 **CMake 제너레이터**를 자동 선택합니다.
  - 예: **Visual Studio 18.x 2026 → `Visual Studio 18 2026`**, Visual Studio 17.x → `Visual Studio 17 2022`
  - 최신 VS에 맞는 제너레이터가 CMake에 없으면 다음으로 오래된 VS 인스턴스로 자동 폴백하고, 모두 없으면 CMake 기본 제너레이터를 씁니다.
- 결과물은 `dist/JasonPark_Peak-01_VST3_Windows_x64.zip`으로 압축되어 **Artifacts** 탭의 `JasonPark_Peak-01_VST3_Windows_x64`에서 내려받을 수 있습니다.

> ⚠️ **GitHub 푸시는 아직 하지 않았습니다.** 재선님께 UI 프리뷰를 보여드리고 OK를 받은 뒤 저장소를 만들고 푸시할 예정입니다.

---

## 7. 윈도우 DAW에 설치하기

1. 빌드한 `JasonPark Peak-01.vst3` **폴더 전체**를 아래 경로에 복사합니다.

   ```
   C:\Program Files\Common Files\VST3\
   ```

   > 관리자 권한이 필요합니다. 복사할 때 "계속"을 눌러 주세요.
   > 권한이 없다면 `C:\Users\<이름>\AppData\Roaming\VST3\` 에 넣어도 대부분의 DAW가 인식합니다.

2. DAW를 완전히 껐다가 다시 켜고 플러그인 목록을 새로고침(Rescan)합니다.
3. 이펙터 목록에서 **JasonPark Audio → JasonPark Peak-01** (카테고리 Fx)을 찾아 트랙이나 마스터에 올립니다.
   - DAW가 자동 지연 보상(PDC)을 지원하면 트랙이 12 ms 지연된 만큼 자동으로 맞춰집니다.

---

## 8. 사운드 메이킹 팁

- **보컬 치찰음·팝 / 플로시브 다듬기**: 배경이 대략 -18 dBFS 부근이라면 `THRESHOLD ≈ -9 dBFS`, `WIDTH 80~150 ms`, `VOLUME DOWN 4~6 dB`부터. `ㅅ/ㅊ/ㅍ` 순간만 쏙 들어가고 목소리 본체는 그대로입니다. `AUTO DETECT`를 켜면 배경 크기에 상관없이 돌발 스파이크만 잡습니다.
- **내레이션·광고 테이크의 돌발 피크(기침, 웃음, 팝)**: `-3 dBFS`로 튀는 한 음만 -6 dB 내려서 주변 -10 dBFS와 비슷하게 맞추기 — `THRESHOLD -9 dBFS · WIDTH 150 ms · VOLUME DOWN 6 dB`.
- **드럼 오버헤드 / 룸 마이크의 유리창 스파이크**: `WIDTH 40~100 ms`, `VOLUME DOWN 3~6 dB`. 짧게 내리므로 심벌의 꼬리나 펌핑이 없습니다.
- **어쿠스틱 기타 피킹 · 슬랩 베이스의 순간 어택**: `WIDTH 20~60 ms`, `VOLUME DOWN 2~4 dB`로 미세 조정. 미리 내려두기 때문에 어택이 깎이지 않고 "튀는 귀"만 줄어듭니다.
- **AUTO DETECT 사용법**: 평소 재생 레벨이 들쭉날쭉한 소스(라이브, 인터뷰, 영상)에서 진가를 발휘합니다. `THRESHOLD`를 `-24 dBFS` 부근에 두면 "배경보다 +5 dB 이상 갑자기 튀는 순간만" 잡습니다. 실수로 너무 낮은 소리도 잡히지 않게 하려면 `THRESHOLD`를 안전선으로 조금 올리세요.
- **VU 읽기**: 바늘이 0 VU를 가리키면 출력 RMS가 -18 dBFS라는 뜻입니다(디지털 피크 미터와 단위가 다름). 감쇠가 작동하면 VU 바늘과 GAIN REDUCTION 미터가 함께 내려가는 것을 보면서 `WIDTH`/`VOLUME DOWN`을 정하세요.
- **완전히 끄기**: `WIDTH`를 0 ms로 내리거나(빨간 `0` 눈금), `VOLUME DOWN`을 0 dB로 내리거나, `IN` 레버를 아래로 내리면 됩니다. 셋 다 비트 단위 무손실 통과입니다.

---

## 9. 검증 결과

### 9.1 C++ DSP 수치 테스트 (`tests/dsp_test.cpp`)

`Source/PeakDsp.h`를 플러그인과 **똑같이 include**해서 실행하는 순수 C++ 테스트입니다. (48 kHz, **102 checks ALL PASS**, 실패 0)

- **VU 교정**: -18 dBFS(stereo) → `vuDb = +0.001`, -15 dBFS → `+3.001`, -38 dBFS → `-19.999`, -18 dBFS(mono) → `+0.001` (허용 ±0.05), 바이패스 중에도 `+0.001`.
- **Lookahead / 총 레이턴시 / 무손실 통과**: Lookahead 576 + OS 224 = **800 샘플(16.667 ms @ 48 kHz)**, 44.1k 753 / 96k 1344 샘플. `WIDTH = 0 ms`, `VOLUME DOWN = 0 dB`, `bypass = true` 각각에서 `max |out[n+D] − in[n]| = 0.000e+00` (비트 단위 일치), 최대 감쇠 0.000 dB.
- **신호**: 배경 피크 -10.00 dBFS(사인 RMS -13.01 dBFS) 0.40 s → 스파이크 피크 -3.00 dBFS(RMS -6.01 dBFS) 0.10 s → 배경 -10.00 dBFS.
- **수동 모드** (`THRESHOLD -9 dBFS, WIDTH 150 ms, VOLUME DOWN 6 dB`):
  - 최대 감쇠량 `6.000 dB`, 트리거 확인.
  - 스파이크 구간 출력 피크 **`-8.953 dBFS`** (−3 − 6 + L +0.02 dB 공차 + Class-A 미세 편차), RMS `-11.976 dBFS` (허용 ±0.20).
  - 스파이크 앞 배경 `-9.964 dBFS`, 뒤 배경 `-9.982 dBFS` — **주변은 그대로** (±0.05 허용).
  - 감쇠 윈도우(1 ms RMS 블록 기준): 387.0 → 559.0 ms, 폭 **172.0 ms** (이론 174.0 ms = 12 ms 어택 + 150 ms 유지 + 12 ms 릴리즈, 허용 ±4 ms), 이후 정확히 0 dB / Idle.
- **AUTO DETECT 모드** (배경 추적 400 ms, 상승 +5 dB, THRESHOLD = 안전선): `-9 dBFS` / `-24 dBFS` 모두 스파이크 자동 감지(최대 감쇠 6.000 dB, 스파이크 `-8.953 dBFS`), `THRESHOLD 0 dBFS`에서는 -3 dBFS 스파이크 미검지(감쇠 0), +4 dB 계단(상승 +5 dB 미만) 미검지.
- **재트리거**: 두 스파이크 각각 `-8.950 / -8.968 dBFS`로 감쇠, 사이/이후 배경 유지. **모노**: 배경 유지, 스파이크 `-8.972 dBFS`.
- **64-bit double 엔진**: 내부 정밀도 타입 `double`(8 bytes) · −100 dBFS 톤이 컬러 경로를 +0.020 dB 그대로 통과 · 디노멀 입력(1e-30) 유한.
- **Half-band FIR 설계**: DC gain 1.000000000000, 대칭(Type-I linear phase), 센터 탭 0.5, 통과대역 리플 0.00003 dB, 0.25 cyc −6.0206 dB, 스톱밴드 **−107.5 dB**.
- **8x 오버샘플링·레이턴시**: 44.1/48/88.2/96/176.4/192/352.8/384 kHz 8개 레이트 모두 임펄스 피크 위치 = 보고 레이턴시(±1 샘플), 1 kHz 단일 게인 +0.020 dB.
- **Discrete Class-A 배음·THD** (1 kHz, 48 kHz 호스트, 8x OS): 0 dBFS **THD 0.1622 %** · H2 −56.89 / H3 −63.69 / H4 −71.42 / H5 −73.46 / H6 −76.21 dBc (H2>H3>…>H7>H8 완만한 테이퍼) · −3 dBFS 0.0738 % · −6 dBFS 0.0516 % · −10 dBFS 0.0323 % · C² 연속(기울기 1.0000→0.0000, 곡률 0.000) · +6 dBFS 버스트 피크 1.768 (입력 2.000, 하드 클립 없음) · 지속 +6 dBFS에서는 ISO 서보 +0.99 dB로 음량 회복.
- **에일리어싱 억제** (15 kHz 0 dBFS): 최악 **−113.80 dBc @ 6 kHz** (OS 없는 호스트레이트 기준 −64.95 dBc 대비 48.9 dB 개선) — 96 dB 이상 억제 충족.
- **2.5 Hz DC 블로커**: DC 0.25 입력 → 1 s 뒤 평균 |y| 1.19e-7 · 비대칭 Class-A 0 dBFS 톤의 DC −9.55e-11.
- **L/R 공차**: L − R = 0.0400 dB (L +0.02 / R −0.02), 2차 배음 L/R 차이 2.7 %.
- **ISO 226 가중 필터**: 29밴드 rms 0.40 dB / 최대 0.81 dB (44.1/48k), 96k rms 0.61 dB, 1 kHz 0.0000 dB.
- **ISO 226 정적 편차**: 100 Hz / 1 kHz / 4 kHz / 8 kHz 모두 **+0.020 dB** (±0.10 허용) · 400 ms 지속 덕킹에서도 서보 변동 최대 0.037 dB → Volume Down 감쇠 보존(홀드 피크 −8.957 dBFS).

실행 방법:

```sh
zig c++ -std=c++20 -O2 -Wall -Wextra -I scratch/vst3-peak-01/Source scratch/vst3-peak-01/tests/dsp_test.cpp -o dsp_test
./dsp_test
```

### 9.2 컴파일 검증 (오류 0 / 경고 0)

- **Zig Clang 22 + JUCE 8.0.4 헤더**로 `Source/PluginProcessor.cpp`, `Source/PluginEditor.cpp`를 `-std=c++20 -O2 -Wall -Wextra -c`로 오브젝트 컴파일 → **오류 0, 경고 0**. `tests/dsp_test.cpp`도 동일 플래그로 경고 0.
  - (컴파일 검증에는 JUCE 8.0.4 원본에 단 한 줄짜리 Clang 22 호환 패치를 적용한 사본(`tmp/eq3/jucemods`)을 include 경로로 사용했습니다. 이는 `juce_AudioPluginInstance.h`의 `AudioPluginInstance(const short[numLayouts][2])` 생성자에서 `std::initializer_list<const short[2]>`로의 암시적 변환이 Clang 22에서 거부되는 문제를 우회한 것이며, 프로젝트 소스와 CMake 설정에는 영향이 없습니다. MSVC 빌드는 원본 JUCE 8.0.4를 그대로 사용합니다.)
- **CMake 설정 검증**: `CMakeLists.txt`를 스텁 제너레이터로 configure하여 `juce_add_binary_data(JasonParkPeakData SOURCES …panel_bg.png, toggle_lever.png, signature_dark.png)`와 `juce_add_plugin(JasonPark_Peak-01 … PRODUCT_NAME "JasonPark Peak-01" … PLUGIN_MANUFACTURER_CODE Jprk … PLUGIN_CODE Jpk1 … FORMATS VST3 Standalone …)` 인자가 정상 전달되는 것을 확인했습니다.
- **UI 프리뷰 검증**: `downloads/jasonpark_peak01_ui_preview_gold_v2.png`(2560×854)를 직접 열어(확대 크롭 포함) 텍스트 겹침·눈금 정렬(THRESHOLD -24…0, WIDTH 0…1000, VOLUME DOWN 0.5 dB 단위 0…12)·빨간 강조(`-6 dBFS`, `2 dB`)·크롬 실버 토글 레버·자필 사인·육각 소켓 나사·앤티크 골드 감쇠 미터 베젤·VU 바늘·LED 표시를 확인했습니다. `downloads/compare_eq01_peak01_gold.png`에서 EQ-01 Gold Edition과 나란히 톤·채도·명암이 일치하는 것도 육안 확인했습니다. 프리뷰는 `PluginEditor.h/.cpp`와 같은 좌표(1280×427 디자인 그리드, `kSrcScale = 0.625`)·같은 각도/테이퍼 공식·같은 색으로 렌더링합니다.

---

## 10. 문제 해결

- **`build_vst3.bat`이 "빌드 도구를 찾지 못했습니다"라고 나옵니다**
  Visual Studio 설치 관리자에서 "C++를 사용한 데스크톱 개발" 워크로드를 설치하고, CMake 설치 시 "Add CMake to the system PATH"를 체크한 뒤 **새 명령 창**에서 다시 실행하세요.
- **Visual Studio 2026(18)에서 CMake 제너레이터 오류가 납니다**
  CMake 3.22 이상이면서 `Visual Studio 18 2026` 제너레이터를 지원하는 최신 CMake인지 확인하세요(`cmake --help`의 Visual Studio 목록). GitHub Actions 스크립트(`ci/build_windows.ps1`)는 최신 VS에 맞는 제너레이터가 없으면 자동으로 이전 VS 인스턴스나 기본 제너레이터로 폴백합니다.
- **CMake 설정이 실패합니다**
  처음 실행 시 JUCE를 내려받으므로 인터넷이 필요합니다. 프록시 환경이라면 JUCE 8.0.4 ZIP을 직접 받아 `-DFETCHCONTENT_SOURCE_DIR_JUCE=C:/path/to/JUCE-8.0.4` 옵션을 붙이세요.
- **DAW 목록에 플러그인이 안 보입니다**
  `JasonPark Peak-01.vst3` 폴더 **전체**를 `C:\Program Files\Common Files\VST3\`에 넣었는지 확인하고, DAW를 재시작한 뒤 플러그인 재검색을 실행하세요. 32비트 호스트에서는 보이지 않습니다.
- **소리가 원본 그대로입니다 / 램프가 꺼져 있습니다**
  `IN` 레버가 아래(OFF)이면 바이패스입니다. 위로 올리면 램프가 켜지고 동작합니다. `WIDTH`가 0 ms이거나 `VOLUME DOWN`이 0 dB여도 바이패스입니다.
- **스파이크인데 볼륨이 안 내려갑니다**
  수동 모드에서는 `THRESHOLD`가 스파이크의 순시 피크(dBFS)보다 낮아야 합니다. `AUTO DETECT` ON이면 배경보다 +5 dB 이상 튀어야 하며, `THRESHOLD`가 안전선(하한)보다 높으면 동작하지 않습니다. 오른쪽 `GAIN REDUCTION` 미터의 `INPUT PEAK` 값을 보면서 `THRESHOLD`를 맞춰 보세요.
- **`AUTO DETECT`를 켰을 때 첫 30 ms의 소리는 자동 감지되지 않습니다 — 정상입니다**
  시작 직후/무음 이후 30 ms는 배경 레벨 학습 구간이라 그 안의 소리로는 트리거하지 않습니다.
- **플러그인을 껐다 켤 때 약간의 딜레이(16.7 ms)가 느껴집니다 — 정상입니다**
  Lookahead 12 ms + 8x 오버샘플링 레이턴시이며 DAW에 `setLatencySamples(800 @ 48 kHz)`로 보고되어 PDC가 적용됩니다. 바이패스에서도 같은 딜레이를 유지합니다.
- **빌드를 깨끗하게 다시 하고 싶습니다**
  프로젝트 폴더의 `build` 폴더를 지우고 `build_vst3.bat`을 다시 실행하세요.

---

## 11. 라이선스 · 자산 메모

- 이 프로젝트는 공식 JUCE(`https://github.com/juce-framework/JUCE`, 태그 `8.0.4`)를 FetchContent로 사용합니다.
- JUCE 8은 **AGPLv3 또는 상용(Commercial) 라이선스**의 듀얼 라이선스입니다. 개인적인 학습·취미·비공개 사용은 AGPLv3 조건으로 무료이며, 플러그인을 판매하거나 배포할 계획이라면 JUCE의 상용 라이선스를 확인해 주세요.
- `Resources/panel_bg.png`, `Resources/toggle_lever.png`는 `JasonPark EQ-01 Feelghood Edition`의 리터칭된 페이스플레이트(재선님이 제공한 실사 패널 이미지 기반)에서 하드웨어 사진 요소(메탈 텍스처, 노브, VU 미터, 토글 베이스, 레일)를 재구성하고 Peak-01 레이아웃·눈금·브랜드 문구를 새로 렌더링한 뒤, 2026-12-22 1차로 `Javry Gold Saturator` 패밀리룩인 브러시드 샴페인 골드로 재질감 처리하고(골드 리컬러 + 육각 소켓 나사), 이어서 **`JasonPark EQ-01 Gold Edition`과 한 세트로 보이도록 앤티크 브론즈-샴페인 골드 팔레트·대비·브러시드 결로 톤 매칭**한 자산입니다. (패널 인쇄 글자는 GNU FreeFont의 FreeSerif Bold Italic으로 렌더링했으며, 폰트 파일 자체는 플러그인에 내장하지 않습니다. 감쇠 미터의 디지털 표시는 Arial / Courier New 계열 폰트를 사용합니다.)
- `Resources/signature_dark.png`는 재선님의 자필 사인 이미지(`drafts/signature_parkjaeseon_sign.png`)를 투명 배경 잉크 스프라이트로 정리한 자산입니다.
- 이 플러그인은 Pultec 계열 아날로그 EQ의 하드웨어 레이아웃과 사운드 특성에서 영감을 받아 독자적으로 설계·구현한 창작물이며, 특정 제조사의 상표·로고·자산을 사용하지 않습니다.

즐거운 사운드 메이킹 되세요! 🎚️

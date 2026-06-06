# 배선 가이드 — 단일선 필드버스 (TDMA 노드 / 2계층 게이트웨이)

> 부품은 전부 보유한 레벨업 골드 키트 + 아두이노 우노 2대로 충당. 새로 살 것 없음. RS-485 안 씀.

이 프로젝트는 **펌웨어를 두 가지로** 쓸 수 있고, 배선은 **두 모드가 거의 동일**하다.

- **(a) 자율 TDMA 모드** — `firmware/node/node.ino`. 각 보드가 작은 실시간 커널(Timer2 EDF)로 여러 로컬 디바이스를 멀티플렉싱하면서, 단일선 버스를 TDMA 슬롯으로 나눠 쓴다. Pi는 `tools/bus_config.py`로 슬롯 스케줄을 계산해 USB로 밀어 넣는 **제어 평면**일 뿐 버스에는 전기적으로 올라가지 않는다.
- **(b) 2계층 게이트웨이 모드** — `firmware/gateway/gateway.ino`. 앱 → 데몬(`ioschedd`, 정책 스케줄링) → USB v1 UART → **코디네이터** 아두이노. 코디네이터는 로컬 디바이스는 직접 실행하고, 원격 디바이스 요청은 단일선 버스로 **노드**에게 LIN식 반이중 CMD/RESP로 전달한 뒤 결과를 데몬에 되돌려준다. 여기서도 Pi는 버스에 없고 USB 사이드채널만 쓴다.

두 모드 모두 버스 물리계층(D2 단일선 + 공통 GND + 10kΩ 풀업 하나)은 **완전히 같다**. 디바이스를 어디까지 다느냐만 다르다.

---

## 0. 한눈에

```
   Arduino A                                        Arduino B
   ┌───────────────┐                             ┌───────────────┐
   │            D2  ├───────────┬───────────────┤  D2            │   ← 버스 (단일선, 오픈드레인)
   │           GND  ├───────────│───────────┬───┤  GND           │   ← 공통 GND (필수)
   │            5V  ├──[10kΩ]───┘           │   │                │   ← 풀업 (어느 보드든 1개만)
   │     (디바이스들) │                       │   │ (디바이스들)    │
   │            USB ├───┐                   │   │  USB├───┐       │
   └───────────────┘   │                   │   └───────────────┘ │
                       │                   │            │        │
              ┌────────┴───────────────────┴────────────┴────────┐
              │  Raspberry Pi  (USB로 두 보드 연결 — 버스엔 없음)   │
              └───────────────────────────────────────────────────┘
```

**핵심:** 두 보드의 **D2끼리 한 선으로**, **GND끼리 한 선으로** 잇는다. 그 버스선과 5V 사이에 **10kΩ 풀업 저항 하나**. 파이는 버스에 연결하지 않고 USB로 각 보드에 따로 붙는다(제어/모니터 전용).

---

## 1. 버스 (가장 중요 — 두 모드 공통)

| 연결 | 비고 |
|---|---|
| A의 **D2** ── B의 **D2** | 버스 데이터선 (오픈드레인 단일선). 점퍼선 1개 |
| A의 **GND** ── B의 **GND** | 공통 기준. **필수** — 없으면 신호 해석 불가 |
| 버스선 ──[**10kΩ**]── **5V** | 풀업. 어느 보드 5V에 한 개만. (내부 `INPUT_PULLUP`도 동작하나 외부 권장) |

- 책상 위 짧은 배선이면 종단 저항(120Ω) 불필요.
- 왜 D2인가: INT0(외부 인터럽트) 가능 핀이라 나중에 CAN식 비트 중재(스트레치)로 확장할 때 재사용할 수 있다. 지금은 일반 GPIO로 충분. (`firmware/*/node_bus.h`의 `BUS_PIN 2`)
- 동작 원리: 어느 보드도 이 핀을 **HIGH로 구동하지 않는다** — `INPUT_PULLUP`(=해제, recessive HIGH) 또는 `OUTPUT LOW`(=dominant, 당김)만 쓴다. 그래서 동시에 송신해도 합선 위험 0 (wired-AND). 자세한 건 `docs/realtime-bus-design.md`.
- 비트레이트는 `node_bus.h`의 `BUS_BITRATE`(기본 **9600 8N1**, 소프트 비트뱅). 프레임이 깨지면 이 값을 낮춰라(§7).

---

## 2. 디바이스 핀맵

### 2-a. 자율 TDMA 모드 (`node.ino`) — 전체 디바이스 슈퍼셋

`node.ino`는 **하나의 펌웨어로 디바이스 슈퍼셋 전부**를 구동한다. 두 보드에 같은 스케치를 올리고, 보드마다 **있는 디바이스만** 달면 된다 — 안 단 핀은 그냥 무해하게 토글된다. (핀 정의는 `firmware/node/node.ino` 상단 핀맵, 태스크 주기는 `setup()`의 `rtos_add_task(...)` 참고.)

| 부품 | 핀 | 키트 부품 | 메모 |
|---|---|---|---|
| 서보모터 | **D9** (신호), 5V, GND | 서보모터 | `task_servo`, Timer1 사용. 빡빡한 데드라인(20ms) |
| 스테퍼(ULN2003 4상) | **D4·D5·D6·D7** = IN1~IN4 | 28BYJ-48 + ULN2003 | `task_step`, 호출당 1풀스텝 |
| LED (빠른 점멸) | **D8** | LED + 저항 | `task_led_fast` (80ms) |
| 릴레이 모듈 | **D10** | 릴레이 모듈 | `task_relay` (1500ms, "딸깍" 소리) |
| 부저(액티브) | **D11** | **액티브** 부저 | `task_event`가 버튼 눌림에 짧게 삐 (120ms). passive/`tone()`은 Timer2 점유라 금지 |
| LED (느린 점멸) | **D12** | LED + 저항 | `task_led_slow` (300ms) |
| 마감미스 표시 | **D13** | 온보드 LED | `task_report`가 마감미스 시 점등 |
| CDS 조도센서 | **A0** | GDS 조도센서 + 10kΩ | `task_cds` (100ms) |
| 온도센서(LM35/서미스터) | **A1** | LM35 또는 서미스터 + 저항 | `task_temp` (250ms) |
| 버튼(비주기 트리거) | **D3** ── 버튼 ── GND | 택트 스위치 | `INPUT_PULLUP`, 누르면 긴급 이벤트 트리거(`task_button`, 5ms 폴링) |

> **주의:** 버튼은 **D3**다 (예전 문서의 D4 아님). `node.ino`의 `#define BTN_PIN 3`. D4~D7은 스테퍼가 점유한다.
>
> 예약 핀: **D0/D1 = USB 시리얼**, **D2 = 버스**. 여기엔 아무것도 달지 마라.

> CDS 분압: `5V ──[CDS]── A0 ──[10kΩ]── GND` (전형적 분압). 조도에 따라 A0가 0–1023.
>
> 온도(LM35): 출력핀 → A1, +는 5V, GND는 GND. 서미스터를 쓰면 분압으로 A1에.

> 비주기 소스로 IR 리모컨을 안 쓴 이유: IRremote가 **Timer2를 점유**하는데 Timer2는 커널 틱이 쓰므로 충돌. 버튼이 안전한 선택. (이 트레이드오프 자체가 임베디드 설계 근거 — 보고서에 쓰기 좋음.) Timer 맵: **Timer2 = 커널 틱, Timer1 = Servo, Timer0 = micros()(버스 비트 타이밍)**.

### 2-b. 2계층 게이트웨이 모드 (`gateway.ino`) — 최소 디바이스

게이트웨이 모드는 위 슈퍼셋을 쓰지 않는다. 역할별로 다음만 단다 (핀: `firmware/gateway/gateway.ino`).

| 보드 | 역할 | 디바이스 | 핀 |
|---|---|---|---|
| A (코디네이터, 기본 빌드) | 로컬 직접 실행 | LED | **D8** (`DEV_LED`) |
| | 로컬 직접 실행 | 서보 | **D9** (`DEV_SERVO`) |
| B (노드, `-DROLE_NODE`) | 버스 너머 원격 | CDS | **A0** (`DEV_CDS`) |

- 코디네이터(A)가 `DEV_CDS` 요청을 받으면 직접 읽지 않고 **버스로 노드(B)에 전달**, B가 A0를 읽어 응답하면 A가 데몬에 중계한다.
- 버스 배선(D2/GND/풀업)은 §1과 동일.

---

## 3. 라즈베리파이 연결

- 각 아두이노를 **USB 케이블로 파이에 연결** → 우노는 보통 `/dev/ttyACM0`, `/dev/ttyACM1`로 잡힌다.
- 파이는 버스에 전기적으로 올라가지 않는다.
  - **TDMA 모드:** 파이는 제어 평면(`bus_config.py`로 슬롯 스케줄 푸시) + 모니터(`bus_monitor.py`).
  - **게이트웨이 모드:** 파이의 데몬 `ioschedd`가 코디네이터와 v1 UART로 대화하는 호스트. 이 링크는 **USB-serial(간단)** 또는 **파이 GPIO UART 직결(레벨 컨버터, §3-b)** 둘 다 가능.
- 어느 포트가 어느 보드인지: `ls /dev/ttyACM*`, 또는 한 보드씩 꽂아 확인.

> 플래싱도 파이에서 `arduino-cli`로 한다(아래 각 모드 절 참고). 별도 PC 불필요.

### 3-b. (게이트웨이 모드) 코디네이터 ↔ 파이 직접 GPIO UART — 레벨 컨버터

게이트웨이 모드에서 데몬↔코디네이터 링크를 **USB 대신 파이의 하드웨어 UART로 직결**할 수 있다 (브리지 칩·USB 스택 없는 순수 2선 UART). **펌웨어는 그대로** — 코디네이터는 어차피 D0/D1 하드웨어 USART(`Serial`)로 통신하고 USB는 그걸 보드의 브리지 칩이 실어 나른 것뿐이라, "브리지 대신 파이가 직접 D0/D1에 붙는" 것이다. 결정성은 단선 버스에 있으므로 이 호스트 링크는 비실시간 제어 평면이고 결론은 USB와 동일 — 다만 진짜 UART 배선을 시연할 수 있다.

> ⚠️ **전압 주의:** 파이 GPIO는 3.3V, 우노는 5V. **우노 TX(5V)를 파이 RX(3.3V)에 직결하면 파이가 상한다.** 반드시 레벨 컨버터(보유 중인 4채널 양방향 3.3↔5V 모듈로 충분 — 이름이 "I2C용"이어도 UART 신호 그대로 통과)를 거친다.

**두 보드 연결 구도:** 파이는 **코디네이터(A)에게만** GPIO UART로 붙는다. 노드(B)는 파이와 직접 연결하지 않고 **버스로만** 닿는다 (파이 하드웨어 UART가 1개뿐이고, 노드는 데몬과 대화하지 않으니 호스트 링크가 필요 없다).

```
파이 ─(GPIO UART·레벨 컨버터)─ 코디네이터 A ══(단선 버스: D2 + 공통 GND + 10kΩ 풀업)══ 노드 B
        데몬 ↔ A 데이터만           전원 USB/5V                              전원 USB/5V
```

- 노드(B)는 **전원(USB 또는 외부 5V) + 버스선(D2·GND·풀업, §1)** 만 있으면 된다. 파이로 가는 데이터선 없음.
- 플래싱은 둘 다 USB로 따로 한다(§5-1; 코디네이터=기본 빌드, 노드=`-DROLE_NODE`). 플래시 후 노드 USB는 전원용으로만.

**배선 (4채널 중 2채널만 사용 — 코디네이터 A ↔ 파이):**

| 레벨 컨버터 | 파이 쪽 (LV=3.3V) | 우노 쪽 (HV=5V) |
|---|---|---|
| 전원 | `LV` ← 파이 `3.3V` (물리 pin 1) | `HV` ← 우노 `5V` |
| 접지 | `GND` ← 파이 `GND` (pin 6) | `GND` ← 우노 `GND` |
| 채널1 | `LV1` ← 파이 `TXD`/GPIO14 (pin 8) | `HV1` → 우노 `RX`/D0 |
| 채널2 | `LV2` → 파이 `RXD`/GPIO15 (pin 10) | `HV2` ← 우노 `TX`/D1 |

- **GND 3개(파이·컨버터·우노)를 전부 공통**으로 — 빠지면 통신 불가.
- **TX↔RX 교차**: 파이 TX→우노 RX, 우노 TX→파이 RX.
- 노드(보드 B)는 데몬과 직접 안 잇는다 — 버스 너머로만 닿으므로 전원(USB 또는 외부 5V)만 주면 된다.

**파이 UART 활성화 (최초 1회):**

1. `sudo raspi-config` → *Interface Options* → *Serial Port* → "로그인 셸로 쓸까?" **No**, "하드웨어 활성화?" **Yes**.
2. `/boot/firmware/config.txt`(구버전은 `/boot/config.txt`)에 추가:
   ```
   enable_uart=1
   dtoverlay=disable-bt
   ```
   `disable-bt`가 안정적인 PL011 UART를 GPIO14/15에 붙인다(블루투스가 점유하던 것을 분리). 이후 `/dev/serial0` → `ttyAMA0`.
3. 리부팅 후 확인: `ls -l /dev/serial0`.

**플래싱 주의 (중요):** D0/D1은 USB 부트로더와 공유한다. **스케치 업로드 때는 레벨 컨버터의 D0/D1 두 선을 잠깐 빼라**(안 그러면 업로드 실패/충돌). 순서: ① USB로 `arduino-cli` 업로드 → ② 컨버터 D0/D1 재연결 → ③ 런타임엔 USB로 시리얼을 보내지 말 것(USB 전원만 OK; 데몬은 `/dev/serial0`을 쓴다).

**실행:**
```
./build/ioschedd /dev/serial0 priority    # 기본 포트가 /dev/serial0이라 생략도 가능
```
- baud는 양쪽 115200 고정(데몬 `DEFAULT_BAUDRATE` ↔ `gateway.ino`의 `Serial.begin`). **레벨 컨버터에서 프레임이 깨지면**(저가 BSS138 모듈은 115200이 빡빡할 수 있음) 양쪽 baud를 함께 낮춰라 — `daemon/src/main.c`의 `DEFAULT_BAUDRATE`와 `firmware/gateway/gateway.ino`의 `Serial.begin()`을 같은 값(예: 57600/9600)으로.

---

## 4. 모드 (a) — 자율 TDMA로 띄우기

### 4-1. 플래시 (파이에서)

**두 보드에 똑같은 `node.ino`를 올린다.** 역할(coordinator/node)과 슬롯은 **펌웨어를 고치지 않고** 부팅 시 파이가 CFG로 정한다 — 그래서 `#define NODE_ID`를 손댈 필요가 없다(그런 매크로도 없다). 파이가 8초 안에 CFG를 안 보내면 노드는 **컴파일 기본값**으로 폴백한다(개발용: 기본 ID는 `BUS_NODE_COORD`=0).

```
arduino-cli compile --fqbn arduino:avr:uno firmware/node
arduino-cli upload  --fqbn arduino:avr:uno -p /dev/ttyACM0 firmware/node
arduino-cli upload  --fqbn arduino:avr:uno -p /dev/ttyACM1 firmware/node
```

### 4-2. 설정 + 실행 (파이)

```
pip install pyserial                                  # 최초 1회
python3 tools/bus_config.py /dev/ttyACM0 /dev/ttyACM1 --monitor
```

- `bus_config.py`가 노드들의 데드라인을 **EDF 순서**로 정렬해 슬롯을 배정하고(슬롯 0 = 비콘, 슬롯 1..N = 노드별 데이터 슬롯), 가장 데드라인이 빠른 노드를 **coordinator**로 지정해 CFG를 USB로 푸시한다. CLI에 적은 포트 순서가 곧 노드 순서다.
- 각 노드는 받은 설정을 `CFG,id=...,coord=...,slot=...` 형태로 에코해 확인해 준다.
- 텔레메트리만 따로 보려면:
  ```
  python3 tools/bus_monitor.py /dev/ttyACM0 /dev/ttyACM1 --log run.csv
  ```
  화면에 캡처된 프레임 수와 노드별 마감미스가 실시간 표시. 버튼(D3)을 누르면 긴급 EVENT 프레임이 슬롯에 끼어드는 걸 관찰. `run.csv`는 그래프화 가능.

> coordinator가 비콘을 쏘고, 나머지 노드가 그 비콘에 시계를 맞춰 자기 슬롯에서만 송신한다. 코디네이터가 먼저 켜져 비콘을 쏘고 있어야 동기가 잡힌다.

---

## 5. 모드 (b) — 2계층 게이트웨이로 띄우기

### 5-1. 플래시 (파이에서)

게이트웨이 모드는 **역할이 컴파일 타임에 고정**된다. 기본 빌드 = 코디네이터, `-DROLE_NODE` = 노드.

```
# 보드 A = 코디네이터 (기본)
arduino-cli compile --fqbn arduino:avr:uno firmware/gateway
arduino-cli upload  --fqbn arduino:avr:uno -p /dev/ttyACM0 firmware/gateway

# 보드 B = 노드 (-DROLE_NODE)
arduino-cli compile --fqbn arduino:avr:uno \
    --build-property "build.extra_flags=-DROLE_NODE" firmware/gateway
arduino-cli upload  --fqbn arduino:avr:uno -p /dev/ttyACM1 firmware/gateway
```

### 5-2. 실행 (파이의 데몬)

데몬을 코디네이터(A) 포트에 붙여 띄운다. **정책은 시작 시 인자로 정해지며 런타임에 못 바꾼다** (`ioschedd <port> <policy>`; 포트 생략 시 기본 `/dev/serial0` = 파이 GPIO UART 직결(§3-b). USB-serial로 붙였으면 `/dev/ttyACM0`(우노)/`/dev/ttyUSB0`(클론)을 명시).

```
make                                      # ioschedd, 예제, 라이브러리 빌드 (CMake 아님, Makefile)
./build/ioschedd /dev/serial0 priority    # GPIO UART 직결(§3-b). USB면 /dev/ttyACM0
```

- 정책: `fifo`, `priority`, `edf`, `rr`(=`round_robin`), `sjf`, `srtf`. 모르는 이름이면 경고 후 fifo로 폴백. 이 환경에선 SRTF==SJF.
- 앱은 유닉스 소켓으로 데몬에 요청하고, 데몬이 정책으로 디스패치 순서를 정해 v1 UART로 코디네이터에 한 번에 하나씩 보낸다.
  - `DEV_LED`(D8), `DEV_SERVO`(D9): 코디네이터가 **로컬 직접** 실행.
  - `DEV_CDS`(A0): 코디네이터가 **버스로 노드에 전달** → 노드가 읽어 응답 → 코디네이터가 데몬에 중계.
- 종료(SIGINT)하면 누적 요청 수와 총 대기시간(us)을 출력한다.

> 게이트웨이의 `softbus.cpp`는 `node/softbus.cpp`의 **의도적 분기 버전**이다: 여기엔 Timer2 커널 틱이 없으므로 비트 타이밍 구간에서 인터럽트를 끈다(연속 부하에서 프레임 깨짐 방지). 두 파일은 이 IRQ 차이 외엔 같게 유지한다. 아두이노는 스케치 디렉터리 안의 소스만 컴파일하므로 공유 대신 복사본을 둔다.

---

## 6. 하드웨어 없이 먼저 검증 (지금 가능)

배선 전에 스케줄링 논지부터 숫자로 확인:

```
make sim      # 데몬 정책 코드를 그대로 링크해 부하 스윕
make sweep    # sweep.png 생성 — 과부하에서 priority는 평탄, EDF 등은 붕괴
```

---

## 7. 안 되면 (트러블슈팅)

- **프레임이 깨짐/안 옴**: `firmware/<node|gateway>/node_bus.h`의 `BUS_BITRATE`를 낮춰라(예: 4800). 소프트 비트뱅이라 9600이 빡빡할 수 있다 — 느릴수록 안정적. TDMA 모드면 `BUS_SLOT_MS`도 비례해 늘릴 것.
- **(TDMA) node가 동기 안 됨**: coordinator가 먼저 켜져 비콘을 쏘고 있어야 한다. 전원/부팅 순서 확인. `bus_config.py`의 CFG 확인 에코가 떴는지 확인.
- **(TDMA) 노드가 컴파일 기본값으로 감**: 부팅 후 8초 안에 파이가 CFG를 못 보냄. `bus_config.py`를 노드 리셋 직후 실행했는지, 포트 순서가 맞는지 확인.
- **(게이트웨이) DEV_CDS만 타임아웃**: 버스/풀업/GND 공통 확인, 노드가 `-DROLE_NODE`로 올라갔는지 확인.
- **(게이트웨이) 데몬이 포트를 못 엶**: 기본 포트는 이제 `/dev/serial0`(파이 GPIO UART). USB-serial로 붙였으면 `/dev/ttyACM0`(우노)/`/dev/ttyUSB0`(클론)을 인자로 명시. GPIO UART인데 안 열리면 §3-b의 파이 UART 활성화(`raspi-config` + `enable_uart`/`disable-bt` + 리부팅)를 확인.
- **(게이트웨이 UART) 프레임 깨짐**: 레벨 컨버터가 115200을 못 버티면 데몬/펌웨어 baud를 함께 낮춰라(§3-b). 우노 TX→파이 RX가 레벨 시프트를 거치는지(직결 금지), GND가 공통인지 확인.
- **버스가 계속 LOW**: 풀업(10kΩ) 연결 확인, GND 공통 확인.
- **servo 떨림(TDMA)**: 버스 송신(~8ms 블로킹)이 control 태스크를 잠깐 밀어서 생기는 지터 — 정상이며 측정 대상(보고서의 실시간 분석 포인트).


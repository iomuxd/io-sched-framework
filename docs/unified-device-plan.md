# 통합 장치 제어 (Option B) — 구현 계획·핸드오프

> 상태: **설계 확정, 미구현.** 다음 세션이 이 문서만 보고 바로 착수할 수 있게 정리한 핸드오프.
> 목표: 데몬(Tier-1 정책 스케줄러)이 **두 보드의 모든 장치**를 명령할 수 있게 한다.
> 코디네이터는 로컬 장치를 직접 실행, 노드(follower)는 버스 너머 원격 장치를 실행. (긴 동작인 스테퍼는 최종적으로 노드 RTOS로 비동기 처리.)

---

## 0. 지금까지 확인된 사실 (= 시작점)

- **전 경로 동작 확인됨**: 앱 → 데몬 → GPIO UART(`/dev/ttyAMA0`) → 코디 → 단선 버스 → 노드 → A0 읽기 → 복귀. CDS 20/20 성공, 평균 왕복 ~20 ms, 마감 미스 0.
- **현재 지원 장치는 3개뿐**: `DEV_LED`(코디 D8), `DEV_SERVO`(코디 D9), `DEV_CDS`(노드 A0). 그 외 전부 `coord_handle`의 `default` → `STATUS_ERR_UNKNOWN_DEV`. → **이게 B에서 확장할 지점.**
- **노드(follower)엔 RTOS 없음**. 요청 오면 A0 한 번 읽고 답하는 단순 핸들러. (RTOS는 별개 펌웨어 `firmware/node`에 있고 자율 동작, 데몬과 무관.)

### 환경 / 치명적 함정 (반복 금지)
- **Pi 펌웨어는 stale 복사본**: `bogamie@192.168.45.108`(host `rasp-24`), repo `~/io-sched-framework`(**git 아님**)의 `firmware/gateway/gateway.ino`는 옛 용어라 **`-DROLE_FOLLOWER`**를 쓴다 (로컬 dev repo는 `ROLE_NODE`). follower를 `-DROLE_NODE`로 구우면 **조용히 coordinator 펌웨어**가 됨 → 버스 타임아웃(0x12). 이거 때문에 ~1시간 날림.
- **D0/D1에 뭐 있으면 업로드 깨짐** (Arduino 공식): 코디는 D0/D1에 레벨컨버터가 물려 있어 **업로드 전 그 2선을 빼야** 함. 노드는 D0/D1 비어 있어 그냥 업로드 OK.
- **공통 GND 필수**: 코디↔노드 GND 공유해야 버스 동작 (노드를 Pi USB에 꽂거나 GND 점퍼).
- **데몬 포트 = `/dev/ttyAMA0`** (Pi4 + `disable-bt` 후 PL011; `/dev/serial0`은 우분투에서 안 생김).
- **`arduino-cli`는 `~/bin/arduino-cli`** (PATH에 없음).
- **`--build-property build.extra_flags=-D...`가 실제 컴파일에 전파 안 될 수 있음** → 확실히 하려면 소스에 `#define` 박거나, 컴파일 후 hex 크기로 검증(코디 ~4250, follower ~4030 bytes).

---

## 1. 하드웨어 인벤토리 (실제 배선된 그대로)

### 코디네이터 (레벨컨버터/파이 GPIO UART에 연결된 보드)
| 장치 | 핀 | 비고 |
|---|---|---|
| 서보모터 | **D9** | 신호선. 빨강=5V, 갈/검=GND |
| LED 빠름 | **D8** | 긴다리=D8, 짧은다리→220Ω→GND |
| LED 느림 | **D12** | 〃 |
| 능동부저 | **D11** | +핀=D11, −핀=GND |

> ~~버튼(택트, D3)~~ — 게이트웨이(데몬 요청) 경로에서 **제외**. 버튼은 비동기 이벤트(엣지) 장치라 요청-스케줄 모델에 안 맞고, 폴링 read는 CdS와 구조가 같아 데모 가치가 없음. 버튼은 이벤트 구동인 자율 노드 펌웨어 `firmware/node`(`task_button`)에만 남김.

### 노드 (follower, 버스에만 연결)
| 장치 | 핀 | 비고 |
|---|---|---|
| 스테퍼 28BYJ-48 + ULN2003 | **D4·D5·D6·D7** | IN1~IN4. VCC=5V, GND=GND |
| 릴레이 모듈 | **D10** | IN=D10, VCC=5V, GND=GND |
| CDS 조도 | **A0** | 분압 5V→CDS→A0→10kΩ→GND |
| LM35 온도 | **A1** | Vcc=5V, Vout=A1, GND=GND |

> 버스 핀 **D2**, USB **D0/D1**은 예약. 손대지 말 것.

---

## 2. 프로토콜 설계 — 장치 ID 배정

**제약**: v1 UART 프레임의 `dev`는 1바이트(0~255, 데몬↔코디). 하지만 **버스 프레임은 `dev`를 3비트**로 인코딩(`(dev & 0x07) << 11`, `gateway.ino`의 `bus_request`). → **원격(버스 너머) 장치 ID는 반드시 ≤ 7.** 로컬 장치는 버스를 안 타므로 ID 제약 없음. `cmd`도 버스에선 2비트(≤3): `CMD_READ`/`CMD_WRITE`면 OK. `val`은 11비트(0~2047).

| DEV_* | 값 | 위치 | cmd | 의미 |
|---|---|---|---|---|
| `DEV_LED` | 0x01 | 코디 로컬 D8 | WRITE | 0/1 |
| `DEV_CDS` | 0x02 | **노드 원격** A0 | READ | 조도 0~1023 |
| `DEV_SERVO` | 0x03 | 코디 로컬 D9 | WRITE | 각도 0~180 |
| `DEV_STEPPER` | 0x04 | **노드 원격** D4-7 | WRITE | 스텝 수(부호: §4) |
| `DEV_RELAY` | 0x05 | **노드 원격** D10 | WRITE | 0/1 |
| `DEV_TEMP` | 0x06 | **노드 원격** A1 | READ | LM35 ADC 0~1023 |
| `DEV_LED_SLOW` | 0x08 | 코디 로컬 D12 | WRITE | 0/1 |
| `DEV_BUZZER` | 0x09 | 코디 로컬 D11 | WRITE | 0/1 (능동부저) |

> `DEV_BUTTON`(0x0A)은 구현에서 제외(위 §1 참고). 0x0A는 미사용으로 비워둠.

원격 ID = {2,4,5,6} 전부 ≤7 ✓. 로컬 ID = {1,3,8,9,10}, 충돌 없음.

---

## 3. 코드 변경 (파일별)

### (a) `common/include/iosched/protocol.h` — 데몬 쪽 DEV_* 추가
위 표의 새 ID(`DEV_STEPPER/RELAY/TEMP/LED_SLOW/BUZZER/BUTTON`) 정의 추가.

### (b) `firmware/gateway/gateway.ino` — 핀·ID 미러 + 핸들러
1. **핀 defines 추가**: `LED_SLOW_PIN 12`, `BUZZER_PIN 11`, `BUTTON_PIN 3`, 스테퍼 `STEP_PINS {4,5,6,7}`, `RELAY_PIN 10`, `TEMP_PIN A1`.
2. **DEV_* 미러** (위 표).
3. **`coord_handle`의 switch 확장**:
   - 로컬 추가: `DEV_LED_SLOW`(digitalWrite), `DEV_BUZZER`(digitalWrite), `DEV_BUTTON`(digitalRead → v1_reply value).
   - 원격 추가: `DEV_STEPPER`, `DEV_RELAY`, `DEV_TEMP` → 기존 `DEV_CDS`처럼 `bus_request(...)`로 포워드.
4. **follower 핸들러(`node_serve`/현재 CDS만) 확장**: `dev`로 분기 —
   - `DEV_CDS` → `analogRead(A0)`
   - `DEV_TEMP` → `analogRead(A1)`
   - `DEV_RELAY` → `digitalWrite(D10, val)`
   - `DEV_STEPPER` → 스텝 이동(§4)
5. **`setup()` 역할별 핀 init**:
   - coordinator: LED/LED_SLOW/SERVO/BUZZER OUTPUT, BUTTON INPUT_PULLUP.
   - follower: STEP_PINS OUTPUT, RELAY OUTPUT, A0/A1 입력(기본).

### (c) `daemon/src/main.c` — device_registry 시드
새 장치에 EMA 초기 추정치 추가(SJF/SRTF용). 선택사항이지만 권장.

### (d) `examples/` — 데모 클라이언트
`stepper_demo`, `relay_toggle`, `buzzer_beep`, `button_watch`, `temp_monitor`(이미 있음) 등. `libiosched`의 `io_read/io_write(dev, val)` 사용.

---

## 4. 스테퍼 / RTOS 고려 (B의 핵심 난점)

28BYJ-48은 스텝당 ~1-2 ms, 한 바퀴 ~2048~4096 스텝 → **블로킹 이동은 버스 타임아웃(30 ms 창) 초과.**

- **v1 (간단, 먼저 이걸로)**: 요청당 **작은 스텝 수(예 ≤16)** 만 블로킹 이동 → 타임아웃 안에 들어옴. 큰 회전은 데몬이 반복 요청. 릴레이·센서는 즉시라 문제없음.
- **v2 (사용자가 원하던 "노드 RTOS가 처리")**: follower에 **EDF RTOS 이식**(`firmware/node/rtos.cpp` 참고). 스테퍼 요청 = 비동기 이동 태스크 enqueue, 버스 응답은 **즉시 ACK**, RTOS가 백그라운드로 스텝. ← 이게 "데몬 요청 → 노드 RTOS 스케줄 처리" 모델의 완성. 작업량 큼, v1 동작 후 진행 권장.

---

## 5. 배포 / Pi 정합 (중요)

로컬 dev repo가 정본(`ROLE_NODE`). Pi는 stale(`ROLE_FOLLOWER`, git 아님). **택1:**
- **(권장) 로컬에서 구현 → Pi로 배포**: `firmware/gateway` 전체를 Pi에 `scp`/`rsync`로 덮어쓰기 → 매크로가 `ROLE_NODE`로 통일됨 → follower를 `-DROLE_NODE`로 구움. (배포 시 `softbus.cpp` 등 모든 파일 포함.)
- **(임시) Pi에서 직접 수정**: 그럼 매크로는 `ROLE_FOLLOWER` 유지. 빠르지만 divergence 지속.

배포 후 재플래시:
1. 코디(기본 빌드): **레벨컨버터 D0/D1 2선 빼고** USB로 업로드 → 다시 연결.
2. 노드(`-DROLE_NODE` 또는 `-DROLE_FOLLOWER`): D0/D1 비어 있으니 USB로 바로. (build.extra_flags 안 먹으면 소스 `#define`.)
3. 검증: 노드 USB로 LED write → **timeout 나야 follower 정상**. 코디 USB로 LED → PASS.

---

## 6. 다음 세션 착수 순서

1. 이 문서 + 메모리 `project_pi_firmware_stale_follower`, `project_unified_device_plan` 읽기.
2. `protocol.h` + `gateway.ino`에 DEV_* / 핀 / 핸들러 추가 (§3, v1 스테퍼).
3. 로컬 빌드 확인 → Pi 배포(§5) → 재플래시.
4. 장치별 클라이언트로 하나씩 테스트 (LED느림, 부저, 버튼, 릴레이, 온도, 스테퍼).
5. 동작하면 (선택) §4 v2로 스테퍼 RTOS 비동기화.

### 빠른 하드웨어 점검 (SSH, 참고)
```sh
ssh bogamie@192.168.45.108
ls -l /dev/ttyAMA0 /dev/ttyACM*          # UART + 보드
cd ~/io-sched-framework
./build/ioschedd /dev/ttyAMA0 priority &  # 데몬
./build/examples/light_monitor            # CDS 왕복 (현재 동작 확인용)
```

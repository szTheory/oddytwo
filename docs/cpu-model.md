# MCS-48 CPU model

This document defines the project-owned CPU subset exercised by the native diagnostic. It describes an Intel MCS-48 source model with deterministic machine-cycle scheduling; it does not claim a complete 8048 implementation or qualification against original Odyssey² hardware.

## Primary source and scope

Program-counter banking follows §3.1.2 of the [Intel MCS-48 Family User's Manual, July 1978](https://bitsavers.trailing-edge.com/components/intel/8048/9800270D_MCS-48_Family_Users_Manual_Jul78.pdf), printed page 3-2 (PDF page 56).

Instruction behavior, byte encodings, cycle costs, RAM layout, ports, program banking, stack, and timer rules are based on the [Intel MCS-48 Family User's Manual, July 1978](https://bitsavers.trailing-edge.com/components/intel/8048/9800270D_MCS-48_Family_Users_Manual_Jul78.pdf). The main references are architecture §§2.1.3–2.1.12 and the detailed instruction entries in §4. The detailed entry for MOV @Rr,A on printed page 4-23 says two cycles, but that conflicts with the same manual's instruction summary and architecture section 2.1.3, which say internal-RAM transfers are one cycle. Intel's [July 1977 MCS-48 manual](https://vtda.org/docs/computing/Intel/98-270B_MCS-48MicrocomputerUsersManualJul77.pdf) independently lists MOV @R,A as one byte/one cycle. This model follows the repeated summary and architecture statements and treats the isolated detailed-entry cycle sentence as an apparent source inconsistency. Detailed entries specify two machine cycles for port input/output, BUS operations, and MOVX.

The admitted byte set below is literal. Any other opcode traps without retiring and preserves its first trap address and byte until reset or successful route replacement. The independent test inventory lists the expected bytes and costs separately from the decoder, then checks all 256 possible byte values.

## State and address model

| State | Current synthetic source model |
| --- | --- |
| Program counter | 12-bit address space with bank-local sequential increment: 7FFh→000h and FFFh→800h; normal increment does not carry through bit 11 |
| Program route | 000h–3FFh reset shim; 400h–BFFh cartridge; C00h–FFFh mirrors cartridge offsets 400h–7FFh |
| Internal RAM | 64 bytes, addresses 00h–3Fh; indirect pointer uses its low six bits |
| Register bank 0 | RAM 00h–07h |
| Register bank 1 | RAM 18h–1Fh, selected by PSW bit 4 |
| Stack | Eight RAM pairs at 08h–17h, selected by PSW bits 0–2 |
| PSW bit 3 | Reads as one and remains one when software writes PSW |
| Program bank | SEL MB0/MB1 changes the latch supplying PC bit 11 for a later JMP/CALL; interrupt service preserves the latch while forcing PC bit 11 low |
| Ports | Private callbacks for BUS, P1, P2, T0, T1 and active-low INT; the installed synthetic route returns released/high input levels |

A CALL stores the address after its two-byte encoding and PSW bits 4–7 in the RAM pair selected by SP, then increments SP modulo eight. RET decrements SP and restores the saved PC while retaining the current PSW upper nibble. RETR also restores the saved PSW upper nibble. The byte layout is PC low byte at the even RAM address, then PSW upper nibble and PC bits 8–11 in the next byte. Eight nested calls use all pairs; a ninth overwrites an existing pair and is not a supported diagnostic. Intel §3.1.2 specifies that bit 11 is not altered by normal PC increment, CALL saves all 12 PC bits, and the MB latch is not changed on return.

The Intel manual describes P1/P2 as quasi-bidirectional ports. For deterministic private tests, a read samples the external level ANDed with the port latch. Thus latch F0h with pins AAh reads A0h. BUS has separate input and output callback paths; BUS logical immediate instructions operate on the prior output latch. The external-data callbacks and selected console wiring below remain private model behavior and do not model physical bus strobes or board-level electrical loading.

## External-data MOVX and selected console wiring

Intel §3.2.2 describes MOVX as a separate two-cycle external-data transfer using the full eight-bit value in R0 or R1, with the pointer left unchanged; the instruction entries on printed page 4-25 confirm the two-cycle cost. The private CPU callbacks `read_external_data(context, address)` and `write_external_data(context, address, value)` keep that path separate from the 64-byte internal RAM, program fetch, and static `INS`/`OUTL BUS` callbacks. An absent read callback supplies FFh; an absent write callback ignores the transfer. The decoder commits the transfer at instruction dispatch and uses the existing two-tick debt model, without claiming sub-cycle RD/WR timing.

Intel §3.7 says MOVX releases BUS to a high-impedance state and destroys an earlier latched BUS output. This model records that transition by setting its private BUS latch to FFh and invoking the existing BUS output callback with FFh. That released-value convention is deterministic software behavior; it does not claim that the original console has a pull-up or samples FFh from a floating bus.

The installed synthetic machine uses the CPU's P1 output latch directly. P13 and P14 are active-low VDC and external-RAM selects; P16 is the active-high RAM-to-VDC copy enable. With unrelated bits high, AFh selects RAM, B7h selects VDC, and E7h selects the documented copy route. P16 high suppresses RAM writes and VDC reads; with both selects active, reads come from RAM and writes go to VDC. These selector meanings and copy direction follow [Boris's Odyssey 2 technical notes](https://atarihq.com/danb/files/o2doc.pdf), §§1.1 and 3–4.

The synthetic external RAM owns 128 bytes and responds only at addresses 00h–7Fh; addresses 80h–FFh do not mirror. If both active-low selects are on with P16 low, this model combines readable values with bitwise AND and sends writes to each selected device. A MOVX read with no responding device returns FFh, and an unselected write is ignored. The high-half decode, overlapping-select policy, and released read value are deterministic model choices corroborated by the pinned [MAME Odyssey² driver](https://github.com/mamedev/mame/blob/6791b703df25abfee13d3c4973a98a148584d066/src/mame/philips/odyssey2.cpp#L370-L397); the cited first-hand notes and service schematic do not independently qualify those electrical cases.

### Admitted VDC registers and scan model

The selected VDC register subset follows shared sprite, grid, status, collision, and beam-strobe mechanisms in Intel's [8245 Rev 0 specification](https://devsaurus.github.io/mcs-48/mcs-48.pdf), printed pages 8–18 (PDF pages 58–67). That document describes an 8245 and supplies shared-family behavior; its PAL sync parameters do not qualify NTSC 8244 timing or physical Odyssey² beam edges.

The private register map uses four interleaved sprite entries at 00h–0Fh: Y at `4*n`, X at `4*n+1`, the 8-bit attribute at `4*n+2`, and an unimplemented upper attribute byte at `4*n+3`. Sprite shape RAM writes span 80h–9Fh, eight bytes per sprite; the prior selected readback at 80h remains the only admitted shape read. A0h is a read/write control latch and A3h is a write-only color latch; an A0h read returns the latched control byte, so the BIOS gfxoff/gfxon read-modify-write preserves display state. A1h is a read/acknowledge status word; A2h writes overlap-enable bits and reads/clears overlap status; A4h reads beam Y; A5h reads beam X and releases a frozen position latch. Unsupported reads return FFh and unsupported writes have no effect. Warm CPU reset preserves VDC state; creation and successful route replacement clear it.

Sprite attributes use Intel's bit layout: bits 3–5 are R/G/B, bit 2 doubles each shape pixel's horizontal and vertical extent, bit 1 enables odd/even-line smoothing, bit 0 adds the X9 delay, and bits 6–7 are ignored. The source delay table has 0, 140, or 280 ns entries. The synthetic raster maps those entries to 0, 1, or 2 integer horizontal samples; this conversion is a deterministic profile rule, not a physical NTSC timing claim. Normal shape pixels occupy 2 horizontal samples by 2 lines; duration uses 4 by 4. Sprite coordinates use `x = 2 * (X + 5)` and `y = Y`. Sprites always set the indexed-palette bright bit. At an overlap, the lowest sprite number supplies the visible color.

Horizontal grid addresses C0h–C8h select columns 0–8; each data bit selects one of rows 0–7. D0h–D8h select those same columns for row 8, using bit 0. E0h–E9h select vertical bars and their eight row-segment bits. The source-model geometry starts at (26,24), steps 32 horizontal samples between column starts and vertical bars, and steps 24 lines per grid row. Horizontal bars are 36 samples wide and 3 lines tall. Vertical segments are 4 samples wide or 32 with A0h bit 7. A0h bit 3 enables grid output, bit 5 independently enables foreground sprites, and bit 6 adds 4-by-3 dot cells at intersections. A3h stores BGR grid bits 0–2, BGR background bits 3–5, and grid-bright bit 6; the public indexed palette reverses BGR fields to RGB and uses bit 3 for brightness. These crop, spacing, and dot dimensions are explicit synthetic conventions informed by the shared-family specification, not a claim of NTSC silicon geometry.

Raster state advances 20 integer dots per CPU machine-cycle tick across 455 dots per line and 263 lines per frame. The 360×243 indexed image records the first 360 dots of the first 243 lines. VDC writes take effect at CPU dispatch, before that tick's dots; a later write never repaints samples already scanned. A1h bit 0 reports H-status for dots 225–412, the separate HBlank interval is dots 366–452, and A4h/A5h beam coordinates are `Y = line mod 256` and `X = floor(dot/2)`. On the original profile A1h bit 3 follows live VBlank from line 242 dot 365 through frame wrap. The frame-IRQ profile latches that edge into bit 3 and the active-low external interrupt request until an A1h read acknowledges it. The request is raised once per frame. A0h bit 1 follows the beam; its falling edge freezes X/Y, an A5h read returns the frozen X and resumes following. A1h bit 1 is 1 while following. A1h returns the status snapshot before clearing sound-service and frame-IRQ requests; it does not clear overlap status or live H/V levels.

A2h's six admitted overlap-enable bits select source classes 0–3 for sprites, 4 for vertical grid, and 5 for horizontal grid/dots. At each scanned sample, each enabled source class reports the other coincident classes; the overlap bits identify report destinations. This deliberately preserves the selected source-to-destination direction of the mask table. Paint priority does not affect overlap collection. An A2h read returns the accumulated snapshot and then clears it. The model has no external-chip or major-system overlap bits, independent H/V interrupts, VDC-to-T1 connection, character ROM, or major-object path. Source-derived shared mechanisms and independently authored literal guest vectors establish only this named model; physical NTSC frame/status/beam phase remains unqualified.

## Admitted opcode bytes and costs

Each row lists literal opcode bytes; Rn means all eight encodings in the inclusive range, and @Ri means the two indirect-register encodings. Costs are CPU machine-cycle ticks.

| Bytes | Instruction family | Ticks |
| --- | --- | ---: |
| 00 | NOP | 1 |
| 80–81; 90–91 | MOVX A,@R0/R1; MOVX @R0/R1,A | 2 |
| 23; B8–BF; B0–B1 | MOV A,#; MOV Rn,#; MOV @Ri,# | 2 |
| A8–AF; A0–A1; F8–FF; F0–F1 | MOV Rn,A; MOV @Ri,A; MOV A,Rn; MOV A,@Ri | 1 |
| 28–2F; 20–21; 30–31 | XCH A,Rn; XCH A,@Ri; XCHD A,@Ri | 1 |
| 17; 18–1F; 10–11; 07; C8–CF | INC A/Rn/@Ri; DEC A/Rn | 1 |
| 03; 13; 43; 53; D3 | ADD #; ADDC #; ORL #; ANL #; XRL # | 2 |
| 68–6F; 60–61; 78–7F; 70–71 | ADD Rn/@Ri; ADDC Rn/@Ri | 1 |
| 48–4F; 40–41; 58–5F; 50–51; D8–DF; D0–D1 | ORL/ANL/XRL Rn/@Ri | 1 |
| 27; 37; 97; A7; 47; 67; 77; E7; F7 | CLR A; CPL A; CLR C; CPL C; SWAP A; RRC A; RR A; RL A; RLC A | 1 |
| 57 | DA A | 1 |
| C5; D5; E5; F5; C7; D7; 85; 95; A5; B5 | SEL RB0/RB1/MB0/MB1; MOV A,PSW; MOV PSW,A; CLR/CPL F0; CLR/CPL F1 | 1 |
| 04,24,44,64,84,A4,C4,E4; 14,34,54,74,94,B4,D4,F4 | JMP; CALL (all eight page selectors, using MB latch) | 2 |
| 83; 93; B3; A3; E3 | RET; RETR; JMPP @A; MOVP A,@A; MOVP3 A,@A | 2 |
| C6; 96; F6; E6; 16; 26; 36; 46; 56; 76; B6; 86 | JZ/JNZ/JC/JNC/JTF/JNT0/JT0/JNT1/JT1/JF1/JF0/JNI | 2 |
| 12,32,52,72,92,B2,D2,F2; E8–EF | JB0–JB7; DJNZ Rn,address | 2 |
| 08; 09; 0A; 02; 39; 3A | INS A,BUS; IN A,P1/P2; OUTL BUS/P1/P2,A | 2 |
| 88; 89; 8A; 98; 99; 9A | ORL BUS/P1/P2,#; ANL BUS/P1/P2,# | 2 |
| 42; 62; 45; 55; 65; 25; 35; 05; 15 | MOV A,T; MOV T,A; STRT CNT; STRT T; STOP TCNT; EN/DIS TCNTI; EN/DIS I | 1 |

Other real MCS-48 instructions remain unsupported: 8243 expander operations and clock-output control. Omitted does not mean NOP; any other byte traps at its PC with its opcode rather than executing as a no-op.

## Literal vectors and evidence

The vectors use manually chosen byte programs and expected values. They do not calculate expectations by running another 8048 core.

| Case | Literal input | Expected result |
| --- | --- | --- |
| Arithmetic tracer | A=FFh; ADD A,#01h | A=00h, CY=1, AC=1; stores 00h/C8h/A5h at RAM 20h–22h and reaches the branch marker in 18 ticks |
| DA A | A=9Bh/AC=0/C=0; A=0Fh/AC=0; A=0Fh/AC=1; A=99h/C=1; A=FAh; A=00h | A=01h/C=1/AC=0; A=15h; A=15h/AC=1; A=F9h/C=1; A=60h/C=1; A=00h. AC is read but never written; C is set by either adjustment. Intel §4 printed page 4-13; the BIOS clock routine uses it at disasm:o2romsrc:0x1CA/0x1D6/0x1EB/0x1FA |
| Register banks | RB0 R0=11h; SEL RB1; RB1 R0=22h | Subsequent indirect stores retain 11h and 22h separately |
| CALL/RET/PSW | At 400h: 94 20, initial PSW=A8h; subroutine executes CLR C, CLR F0, RET | RAM 08h=02h, RAM 09h=A4h; returns to 402h with SP=0 and PSW upper flags cleared |
| Eight stack levels | CALLs at 400h, 410h, …, 470h to 410h, 420h, …, 480h | All eight RAM pairs contain their literal return PCs and saved A0h PSW upper nibble; SP wraps to zero; eight RETs unwind to 402h |
| Conditional page edge | JC at 4FEh, operand at 4FFh, CY=1 | 420h; the branch page is PC after opcode fetch, before operand fetch |
| Conditional page boundary | JC at 4FFh, operand at 500h, CY=1 | 520h |
| Program bank | SEL MB1 then JMP 004h; CALL at FFEh with operand 40h and MB1 selected | JMP reaches 804h; CALL saves return PC 800h and RET restores 800h |
| Banked sequential fetch | MOV A,# at 7FFh with bytes at 000h=5Ah and 800h=A5h; MOV A,# at FFFh with bytes at 800h=5Ah and 000h=A5h | First immediate reads 5Ah and leaves PC=001h; second reads 5Ah and leaves PC=801h. NOP at FFFh leaves PC=800h |
| Interrupt program bank | External interrupt from PC=C32h with MB1 latched; handler CALL to 420h, RET, then RETR; separate handler executes SEL MB1 then JMP 420h | Entry vectors to 003h without changing the MB latch; handler JMP/CALL targets stay in bank 0; RET while service is active returns to 432h; RETR restores C32h and ends lockout; later JMP honors the retained/set MB1 latch and reaches 840h |
| Program table | MOVP at 450h with A=7Ah and program[47A]=C3h; MOVP3 with A=21h and program[321]=6Dh; JMPP at 550h with A=33h and table[533]=96h | A=C3h and then A=6Dh with PC restored after each MOVP; JMPP reaches 596h |
| Shim boundary | Shim[3FF]=23h; cartridge[000]=5Ah and [001]=A0h; R0=20h | The immediate operand crosses 3FFh/400h and RAM[20h] becomes 5Ah |
| Cartridge mirror boundary | Bank-one JMP reaches BFFh; cartridge[7FF]=23h; cartridge[400]=5Ah; cartridge[401]=A0h | Operand fetch at C00h reads mirror offset 400h and RAM[20h] becomes 5Ah |
| Port pins | OUTL P1,A with A=F0h; external P1 pins=AAh; IN A,P1 | A=A0h |
| BUS | BUS input=3Ch; OUTL BUS,A with A=5Ah; ORL BUS,#A5h; ANL BUS,#F0h | INS reads 3Ch; output callback sees 5Ah, FFh, then F0h |
| MOVX callbacks | Execute all four forms with R0/R1 set to 3Fh, 40h, 7Fh, 80h, and FFh | External callbacks receive each raw address; each form costs two ticks and leaves its pointer unchanged |
| Console RAM/VDC copy | Seed external RAM[6Ah]=5Ah under AFh; use E7h to transfer through VDC[80h]; read under B7h and reread source under AFh | Internal RAM[21h] and RAM[22h] both become 5Ah; changing the guest seed to A6h changes both results to A6h |
| Input and console diagnostic route | The cartridge keeps the tick-7 RAM[20h]=5Ah marker, then jumps to the internal-shim guest. Complete key/joystick snapshots are scheduled at tick 17 and released at tick 32; the guest scans P2/BUS and copies external RAM[6Ah] through VDC[80h] | At tick 88, literal stores are RAM[23h]=E8h, [24h]=EAh, [25h]=EDh, [26h]=5Ah, and [27h]=5Ah. The independent byte/address/tick listing and wrong/missing schedule observations are in the [diagnostic fixture record](diagnostic-fixture.md) |
| Input-driven A/V route | The original guest reads the keyboard and both electrical ports, then writes the saved key to sprite attributes, port 1 to the grid color latch, and port 0 to tone byte A9h. It enables the selected grid, sprite collision, display, and A1 sound-service path | At tick 5984 the independently listed run observes sprite/grid colors `0Dh/0Ch`, 65 timestamped audio records through tick 5915, two serviced sound requests, VBlank and collision markers. The installed consumer checks all four frame ticks and all 263 samples through tick 23933, including a partitioned run; full literals and rights limits are in the [diagnostic fixture record](diagnostic-fixture.md) |
| Unsupported repeat | Default shim consumes its two ticks then cartridge opcode 06h is fetched | Trap remains at 400h/06h; subsequent calls consume zero time/work and retire no instruction; RAM is unchanged |

Intel's DJNZ detailed entry says a jump starting at byte location 255 must target the following page. The same sequential-fetch page convention is applied to the conditional branch cases above; the 4FEh/4FFh tests prevent choosing the operand page by advancing PC too far. Program mapping and mirror behavior are additionally exercised through the public machine API.

The cpu_opcode_coverage case holds its own opcode-range/cost manifest and dispatches each byte from 00h through FFh. Every listed byte must retire with its declared cost; every other byte must trap at the supplied PC with the supplied byte. Family vectors add meaningful initial and final state for register endpoints, both indirect pointers, arithmetic flags, stack, table flow, pins and outputs.

The Phase 19 census reports `census:first_trap@null` at the 600-frame target, and the 60-second probe reports no trap; no opcode beyond `57` (DA A) is added. A future trap is an evidence event that requires a new literal vector or an explicit refusal, never a silent fallthrough.

## Time and hardware qualification boundary

One guest tick is one 8048 machine cycle in this selected source model. Per-instance CPU debt survives API call boundaries; each consumed cycle advances guest time and the deterministic timer model. The CPU callbacks and program route are private and synchronous.

### Timer, counter, and interrupt model

The [Intel MCS-48 manual](https://bitsavers.trailing-edge.com/components/intel/8048/9800270D_MCS-48_Family_Users_Manual_Jul78.pdf), architecture §§2.1.9–2.1.10 and §4 entries, specifies the following source behavior: STRT T clears the divide-by-32 prescaler but leaves the timer byte unchanged; the timer advances once per 32 machine cycles; wrap sets TF; an enabled timer/counter overflow can request an interrupt. STRT CNT counts T1 high-to-low transitions, at most once per three instruction cycles. Intel's interrupt description gives external INT priority over a simultaneous timer request, routes them through 003h and 007h, locks out nesting until RETR, and restores saved upper PSW bits with RETR. RET does not restore them. DIS TCNTI disables timer requests and clears a pending request; JTF tests and clears TF.

The deterministic scheduler applies instruction effects at dispatch and advances timer/counter state after each charged machine-cycle tick. It considers interrupts only when a positive-work call reaches an instruction boundary with no outstanding instruction debt. External INT is sampled as an active-low level at that boundary, then considered before a pending enabled timer request. Interrupt entry saves PC/status and vectors into the lower 2 KiB with PC bit 11 held low, but leaves the MB latch unchanged; it consumes two charged ticks and does not retire a guest opcode. While service is active, JMP/CALL targets remain in the lower bank even if SEL MB1 changes the latch for use after RETR. RET during service returns with bit 11 low and does not end lockout; RETR restores the saved full PC and status, then ends service. These rules follow Intel §3.1.2 (printed page 3-2/PDF 56). The scheduler's instruction-boundary convention is coarse: it is not the Intel ALE sampling circuit, and makes no claim about the first-cycle aperture of a two-cycle opcode or sub-cycle T1 transitions. Counter inputs are sampled once per charged tick; accepted falling edges must be at least three ticks apart.

| Case | Literal setup and boundary | Expected result |
| --- | --- | --- |
| Timer prescaler | Seed T=FEh; STRT T; count its charged cycle. After 31 running ticks T remains FEh; after 32 it is FFh; after 64 it wraps to 00h | TF is set only at wrap; no interrupt request is latched when timer interrupts are disabled. MOV A,T reads 00h; JTF branches once then falls through; STOP TCNT stops later increments |
| Event counter | Seed T=FEh, start with T1 high, then sample levels 1,1,1,0,1,0,1,0 on ticks 1–8 | Falling edges at ticks 4 and 8 produce FFh then 00h/TF; the tick-6 edge is too soon and ignored. STOP TCNT prevents later edges from counting |
| Timer interrupt guest | Public shim/cartridge guest seeds T=FEh, enables timer interrupts, and overflows on tick 71 during a two-cycle MOV | Dispatch waits for the next instruction boundary, enters 007h, stores 71h at RAM[21h], and RETR returns |
| Priority and lockout | Private CPU vector has an enabled timer request and active-low INT at the same boundary | External vector 003h wins and leaves timer request pending. No nested dispatch occurs during service; RETR returns saved PC/status and then timer vector 007h is eligible. RET alone does not release lockout |
| Split advancement | Run the timer guest once to tick 90, then again as one-tick calls with zero-work and exact-boundary calls at ticks 0, 71, 72, and 73 | Both runs produce identical RAM, 90 guest ticks, 90 work units, and retired-opcode counts; no handler store occurs until positive work after the pending instruction debt completes |
| Warm reset | Public guest reaches tick 49 with RAM[20h]=01h, A=5Ah, T=FFh and timer interrupt enabled; reset, advance, and read the same guest state through RAM stores | Reset preserves absolute guest time, RAM, A, and T; it stops the timer/counter and clears overflow/request, interrupt-enable, debt, and trap state. A second reset after an unsupported trap resumes at the same epoch |

The branch-page vectors also record the manual's DJNZ boundary example at printed page 4-15 (PDF page 83): a branch starting at byte 255 targets the following page. Conditional branches use the page containing the operand-fetch address: after fetching the opcode, PC points at the operand before it is read. With low byte 20h, opcode 4FEh/operand 4FFh reaches 420h, while opcode 4FFh/operand 500h reaches 520h. All timer and interrupt results above establish only this CPU source model and the locally authored diagnostic route. They do not establish original-chip sub-cycle T1 sampling, board-level 8244/8245 phase, electrical keyboard encoding, firmware compatibility, or qualification of an Odyssey² board profile; those claims require independent hardware or primary timing evidence.

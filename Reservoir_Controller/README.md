# STM32 Vineyard Reservoir Controller

This NUCLEO-F401RE bench prototype models a reservoir feeding three vineyard irrigation zones. The operator sets the inlet window, the order of the zones and the motor duty over USART2. A servo selects the pipe and an L9110 reverses the DC motor between filling and irrigation. One simulated hour lasts 12 seconds, so a full day runs in 4 minutes 48 seconds.

## Build and run

1. In STM32CubeIDE, select **File > Import > General > Existing Projects into Workspace** and import this directory. Build the Debug or Release configuration. The project includes its STM32CubeF4 V1.28.3 HAL and CMSIS drivers, startup code and linker scripts.
2. Connect a NUCLEO-F401RE through ST-LINK and flash the build. Open the virtual COM port at **115200 baud, 8 data bits, no parity, 1 stop bit**, with flow control and local echo off. Press RESET to enter setup.
3. Select a duty option for the inlet and each distinct zone. Option 0 reads the potentiometer. Options 1, 2 and 3 select 70%, 85% and 99% duty. Enter the inlet first, then the zones in the desired order. Give each line a start and stop hour. Adjacent windows may share a boundary. Enter 00 as the final stop for a run through midnight.
4. Check the schedule in the terminal. When the onboard LED flashes, press and release B1 to start. The LED stays on during the run. Press RESET to configure another day.

The checked-in [application source](Core/Src/main.c) contains the control logic, peripheral initialization, low-level setup and interrupt handlers. Build the supplied sources directly. Regenerating C from the CubeMX pin configuration can overwrite the application.

## Control and reporting

- **Fill and distribution.** Three consecutive readings at or above 90% stop the inlet. The zones can run only after a confirmed fill. Switching pipes stops the motor and gives the servo 400 ms to move.
- **Level sensing.** TIM3 captures the HC-SR04 echo pulse with 1 µs resolution. The firmware requests a reading every 100 ms and converts distance to a 0–99% level. A missing echo pauses the motor until a valid sample returns.
- **Empty alarm.** After a confirmed fill, the first 0% reading pauses the motor. Three consecutive 0% readings end the run, clear the two-digit display and flash the RGB LED white. A positive reading before confirmation permits the schedule to resume.
- **Hourly output.** The terminal records the pipe and last applied duty for the hour that just ended, motor-shaft RPM, and the most recent depth. RPM uses encoder pulses from the final ten seconds of each simulated hour. The timer PCB and terminal update depth together at the hour boundary.

## Hardware connections

| Interface | STM32 pins | Role |
| --- | --- | --- |
| Serial terminal | PA2 TX, PA3 RX | USART2 schedule entry and hourly reports |
| Pump motor | PB6, PB7 | TIM4 channels 1 and 2 drive opposite L9110 inputs at 500 Hz |
| Shaft encoder | PB2 | EXTI2 counts rising edges with a 3.3 V pull-up |
| Distributor servo | PA0 | TIM2 channel 1 selects the inlet or one of three zones at 50 Hz |
| HC-SR04 | PB8 trigger, PA6 echo | TIM3 channel 1 measures the return pulse |
| Speed potentiometer | PB1 | ADC1 channel 9 maps the wiper voltage to 0–100% duty |
| RGB indicator | PA12 red, PA11 green, PA8 blue | Purple for the inlet, red/green/blue for zones 1/2/3, flashing white for empty |
| Two-digit timer PCB | PB12–PB15 tens, PC0–PC3 ones | Two buffered four-bit BCD values show reservoir depth |
| Run controls | PC13 button B1, PA5 LED LD2 | Debounced start input and ready/running indication |

The adapter uses 74HCT541 buffers for the 5 V digital outputs and a 74HC4050 for the ultrasonic echo into the 3.3 V MCU. The external 5 V servo supply and 6 V motor supply share ground with the Nucleo. Power the timer PCB from the Nucleo 5 V rail and set it to LOAD with SW9 on and the remaining switches off.

## Calibration

The constants at the top of [main.c](Core/Src/main.c) set the HC-SR04 full and empty distances (5 cm and 30 cm), encoder scale (20 rising edges per motor-shaft revolution) and distributor servo positions. The inlet uses a 2200 µs pulse. Zones 1, 2 and 3 use 800, 1200 and 1700 µs respectively. Adjust these values to the target travel, encoder wheel and servo alignment on the bench.

## Proteus adapter PCB

The [Proteus project](hardware/Reservoir%20Adapter.pdsprj) contains the schematic and both copper layers. CN7 and CN10 mate with the Nucleo. The adapter routes the motor driver, ultrasonic sensor, encoder, servo, RGB LED and timer-display connector. The two layout views below show the pad and track geometry from the native design, looking directly at each face.

| Top copper and connector labels | Bottom copper |
| --- | --- |
| ![Top copper and connector labels of the reservoir adapter](hardware/adapter-top.png) | ![Bottom copper viewed from the underside](hardware/adapter-bottom.png) |

## Video demonstration

The reservoir demonstration video will be linked here when available.

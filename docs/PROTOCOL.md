# Serial protocol

[← Back to the overview](../README.md)

115,200 baud link, one command per line.

| Mac → Arduino                | Arduino → Mac                                  |
|------------------------------|------------------------------------------------|
| `CMD:PING`                   | `RSP:PONG`                                     |
| `CMD:FRAME` / `CMD:FRAME:<k>`| `RSP:OK`, then `RSP:DONE:<pos>` (k < 0 rewinds)  |
| `CMD:STEP:<n>`               | `RSP:OK`, then `RSP:DONE:<pos>`                 |
| `CMD:HOME`                   | `RSP:OK`, then `RSP:DONE:<pos>` (back to 0)    |
| `CMD:ZERO`                   | `RSP:OK`                                       |
| `CMD:STOP`                   | `RSP:OK` (then `RSP:DONE` if a move requested by the Mac was running) |
| `CMD:ENABLE` / `CMD:DISABLE` | `RSP:OK`                                       |
| `CMD:SET_SPEED:<steps/s>`      | `RSP:OK`                                       |
| `CMD:SET_ACCEL:<steps/s²>`     | `RSP:OK`                                       |
| `CMD:SET_FRAME_STEPS:<n>`    | `RSP:OK`                                       |
| `CMD:STATUS`                 | `RSP:STATUS:<IDLE\|MOVING\|RUNNING\|DISABLED>:<pos>:<steps/frame>` |
| `CMD:RUN`                    | `RSP:OK`, then `RSP:FRAME:<k>:<pos>` at every frame (motor running continuously) |
| `CMD:RUN:WAIT`               | same, but the motor waits for `CMD:NEXT` before moving past the next frame |
| `CMD:NEXT`                   | `RSP:OK` (photo taken: the motor may move past the next frame) |
| `CMD:SET_HOLD:<steps>`         | `RSP:OK` (wait point in `RUN:WAIT` mode, in steps after the start of the frame) |

Errors are returned as `RSP:ERROR:<reason>` (`BUSY`, `DISABLED`, `UNKNOWN_CMD:…`). `RSP:READY` is sent at boot. Any other line is a human-readable message, which the app ignores.

To test without the app: open the Arduino IDE serial monitor at 115200 baud, with "New Line", and type `CMD:STATUS` or `CMD:FRAME`.

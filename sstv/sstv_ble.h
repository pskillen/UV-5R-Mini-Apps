// The phone's side of the radio: one Bluetooth LE link with the service of sstv_proto.h and a queue of frames. Nothing here waits.
#ifndef SSTV_BLE_H
#define SSTV_BLE_H

#include <stdbool.h>
#include <stdint.h>

bool    BLE_Start(void);                 // takes the scratch RAM; false: no Bluetooth, or another app has it
void    BLE_Stop(void);                  // up to 250 ms, so that the phone hears of it
void    BLE_Tick(void);
#define BLE_KEEP 12672u                  // bytes: 128 x 99 points
uint8_t *BLE_Deep(bool deep);            // the queue empty again. Deep: room for 96 frames; else 16, and BLE_KEEP bytes of the RAM for the caller (0: no Bluetooth)
unsigned BLE_Room(void);                 // frames that fit, some left for STATUS and END
bool    BLE_Idle(void);                  // all of them are at the phone
void    BLE_Fast(bool on);               // the interval asked for: 45 ms (320 points) or about 100 ms, which disturbs the wire's samples less
bool    BLE_On(void);
bool    BLE_Linked(void);                // a phone is connected
bool    BLE_Listening(void);             // and wants the frames
bool    BLE_Joined(void);                // true once after a phone began to listen
// A whole frame. Without room the oldest LINE or STATUS that has not begun goes; START and END stay. Nobody listens: dropped.
void    BLE_Frame(uint8_t type, const uint8_t *frame, unsigned n);
uint32_t BLE_Dropped(void);              // frames that found no room

#endif

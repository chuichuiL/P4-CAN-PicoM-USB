#pragma once
// ESP32-P4-Pico-M (headless, no C6). CAN pins follow the upstream defaults
// (GPIO23 is brought out on the 40-pin header). WiFi/BLE disabled via
// P4CAN_HEADLESS.
#define CAN_BODY_TX 20
#define CAN_BODY_RX 21
#define CAN_CHASSIS_TX 22
#define CAN_CHASSIS_RX 23
#define CAN_PARTY_TX 26
#define CAN_PARTY_RX 27
#define HOSTED_CLK 18
#define HOSTED_CMD 19
#define HOSTED_D0 14
#define HOSTED_D1 15
#define HOSTED_D2 16
#define HOSTED_D3 17
#define HOSTED_RESET 54
//DELETE THIS FOR C5
#define HOSTED_C6_BOOT 6

// Headless build: no C6 -> no WiFi web dashboard / BLE. CAN runs on the P4
// TWAI controllers with the vehicle profile provisioned at first boot.
#define P4CAN_HEADLESS 1

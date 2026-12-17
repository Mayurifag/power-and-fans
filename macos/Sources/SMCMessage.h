#include <stdint.h>

typedef struct {
    uint32_t key;
    uint8_t versionAndPowerLimits[24];
    uint32_t size;
    uint32_t type;
    uint8_t attributesAndPadding[4];
    uint8_t result;
    uint8_t status;
    uint8_t command;
    uint8_t reserved[5];
    uint32_t value;
    uint8_t remainingBytes[28];
} SMCMessage;

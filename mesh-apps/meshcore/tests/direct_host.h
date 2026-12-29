static const void *mock_feature(uint16_t id, uint16_t rev);
#define SYS_Feature mock_feature
#include "host.h"
#undef SYS_Feature
int mock_status = BLE_CENTRAL_IDLE;
unsigned submitted;
static bool mock_pair(uint16_t handle, uint32_t pin)
{
 if (handle != 1) return false;
 if (pin != UINT32_MAX) submitted = pin + 1;
 mock_status = BLE_CENTRAL_BUSY;
 return true;
}
static int mock_get(uint16_t handle) { return handle == 1 ? mock_status : BLE_CENTRAL_FAILED; }
static const BleCentralFeature_t mock_api = { sizeof mock_api, 1, mock_pair, mock_get };
static const void *mock_feature(uint16_t id, uint16_t rev) { return id == SYS_FEATURE_BLE_CENTRAL && rev == 1 ? &mock_api : 0; }

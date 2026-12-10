#include "imu_service_port.h"

static i2c_master_bus_handle_t s_bus = nullptr;

void imu_service_port_bind_i2c(i2c_master_bus_handle_t bus)
{
    s_bus = bus;
}

extern "C" i2c_master_bus_handle_t bsp_i2c_get_handle(void)
{
    return s_bus;
}

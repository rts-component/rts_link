#include "vars.h"

bool usb_disk_exit = false;

bool get_var_usb_disk_exit()
{
    return usb_disk_exit;
}

void set_var_usb_disk_exit(bool value)
{
    usb_disk_exit = value;
}

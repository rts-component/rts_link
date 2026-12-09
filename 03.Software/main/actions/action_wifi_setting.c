#include "actions.h"
#include "images.h"
#include "screens.h"
#include "eez-flow.h"
#include "vars.h"
//#include "wifi_station.h"

void action_wifi_setting_new(lv_event_t *e)
{
    if((!objects.wifi_ssid) || (!objects.wifi_pwd)) return;

    //wifi_station_set_new(lv_textarea_get_text(objects.wifi_ssid), lv_textarea_get_text(objects.wifi_pwd));
}
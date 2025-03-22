#ifndef _WEATHER_REQUEST_H_
#define _WEATHER_REQUEST_H_

void weather_request(void(*callback)(char* city_str,char *temp_str,char *status_str,char *code_str));

#endif
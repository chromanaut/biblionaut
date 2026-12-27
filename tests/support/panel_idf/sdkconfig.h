#pragma once

// A stand-in for the settings that ESP-IDF generates (idf_model.h), with
// those of a firmware that has power management (app/firmware/sdkconfig.power).

#define CONFIG_PM_ENABLE 1
#define CONFIG_PM_LIGHT_SLEEP_CALLBACKS 1

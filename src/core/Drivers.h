#pragma once
#include "Common.h"

struct DriverInfo {
    std::string name, source, description, tmpl, url, library, path;
    std::string match, website;
    bool installed = false, downloadable = false;
};

std::vector<DriverInfo> listDrivers();
std::string installDriver(const std::string &);
std::string driversDir();

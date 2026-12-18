#pragma once

// Linux libraries a Windows host lacks (FreeType, libpci), answered from
// the loader (hostLibsBridge.cpp).
namespace HostLibsBridge
{
    void initBridges();
}

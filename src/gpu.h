// Which graphics cards the PC has, whatever their drivers can do. Used to say precisely why
// nothing can be fixed ("an NVIDIA card without its driver", "Intel graphics only") and to
// put the cards and driver versions in the log for bug reports. Reading needs no
// administrator rights and loads no driver library.
#pragma once
#include <string>
#include <vector>

namespace gpu {

enum class Vendor { Nvidia, Amd, Intel, Other };

struct Adapter {
    Vendor vendor;
    std::wstring name;            // as Device Manager shows it
    std::wstring driverVersion;   // "" if not known
    bool drivesDisplay;           // a display on the desktop is connected to it. False for, say, the
                                  // graphics built into a Ryzen or Intel CPU when the monitors are
                                  // on the graphics card.
    bool disabled;                // switched off in Device Manager (or by the BIOS): not counted at all
};

// The display adapters that are present. VRRDEFLICKER_TEST_GPU (a PCI vendor id such as
// 10DE) makes every adapter count as that vendor's, and VRRDEFLICKER_TEST_GPU_IDLE=1 makes
// none of them drive a display, for the end-to-end test under Wine. Only the test build
// (built with VRRDEFLICKER_TEST) reads them.
std::vector<Adapter> List();

// True if there is an adapter of that vendor that is not disabled; with `driving`, only one
// that drives a display.
bool Has(const std::vector<Adapter>& adapters, Vendor vendor, bool driving = false);
const wchar_t* VendorName(Vendor vendor);

}  // namespace gpu

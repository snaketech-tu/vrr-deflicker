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
};

// The display adapters that are present. VRRDEFLICKER_TEST_GPU (a PCI vendor id such as
// 10DE) makes every adapter count as that vendor's, for the end-to-end test under Wine.
std::vector<Adapter> List();

bool Has(const std::vector<Adapter>& adapters, Vendor vendor);
const wchar_t* VendorName(Vendor vendor);

}  // namespace gpu

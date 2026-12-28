#pragma once
#include <IOKit/IOService.h>
#include <IOKit/usb/IOUSBHostDevice.h>
#include <IOKit/usb/IOUSBHostInterface.h>
#include <IOKit/usb/IOUSBHostPipe.h>

class QcaBtUSBDevice : public IOService {
    OSDeclareDefaultStructors(QcaBtUSBDevice)

public:
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool start(IOService *provider) override;

private:
    enum : UInt8 {
        kQcaPatchUpdate      = 0x01,
        kQcaCheckStatus      = 0x05,
        kQcaGetTargetVersion = 0x09,
    };

    enum : UInt8 {
        kQcaSysCfgUpdated = 0x40,
        kQcaPatchUpdated  = 0x80,
    };

    struct __attribute__((packed)) QcaVersion {
        UInt32 romVersion;
        UInt32 buildVersion;
    };

    static constexpr UInt32 kRampatchHeaderSize = 28;
    static constexpr UInt32 kNvmHeaderSize = 4;
    static constexpr UInt8 kReady = kQcaPatchUpdated | kQcaSysCfgUpdated;
    static constexpr UInt32 kMaxChunkSize     = 4096;
    static constexpr UInt32 kReadTimeoutMs    = 1000;
    static constexpr UInt32 kControlTimeoutMs = 5000;

    bool initializeController(IOUSBHostDevice *dev);
    IOReturn waitForStatus(IOUSBHostDevice *dev, UInt8 required, UInt8 &status);

    bool openDeviceWithRetry(IOUSBHostDevice *dev, int maxAttempts, UInt32 delayMs);
    void registerUnregisteredInterfaces(IOUSBHostDevice *dev);

    IOReturn sendVendorRead(IOUSBHostDevice *dev, UInt8 request, void *buffer, UInt16 length);
    template <UInt16 headerSize>
    IOReturn downloadBlob(IOUSBHostDevice *dev, IOUSBHostPipe *bulkOutPipe,
                          const UInt8 *data, UInt32 size, const char *label);
    bool ensureFirmwareLoaded(IOUSBHostDevice *dev);
};

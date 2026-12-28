#pragma once
#include "QcaBtWake.hpp"
#include <IOKit/IOService.h>
#include <kern/thread_call.h>
#include <IOKit/usb/IOUSBHostDevice.h>
#include <IOKit/usb/IOUSBHostInterface.h>
#include <IOKit/usb/IOUSBHostPipe.h>

class QcaBtUSBDevice : public IOService {
    OSDeclareDefaultStructors(QcaBtUSBDevice)

public:
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;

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

    IOUSBHostDevice *_device = nullptr;
    IONotifier *_wakeNotifier = nullptr;
    thread_call_t _wakeCall = nullptr;
    QcaBtWake _wakeState;
    UInt32 _wakeRecoveries = 0;

    static IOReturn powerMessage(void *target, void *, UInt32 message, IOService *, void *, vm_size_t);
    static void checkWake(thread_call_param_t target, thread_call_param_t);
    bool initializeController(IOUSBHostDevice *dev, bool wake);
    IOReturn waitForStatus(IOUSBHostDevice *dev, UInt8 required, UInt8 &status);

    bool openDeviceWithRetry(IOUSBHostDevice *dev, int maxAttempts, UInt32 delayMs);
    void registerUnregisteredInterfaces(IOUSBHostDevice *dev);

    IOReturn sendVendorRead(IOUSBHostDevice *dev, UInt8 request, void *buffer, UInt16 length);
    template <UInt16 headerSize>
    IOReturn downloadBlob(IOUSBHostDevice *dev, IOUSBHostPipe *bulkOutPipe,
                          const UInt8 *data, UInt32 size, const char *label);
    bool ensureFirmwareLoaded(IOUSBHostDevice *dev, bool wake);
};

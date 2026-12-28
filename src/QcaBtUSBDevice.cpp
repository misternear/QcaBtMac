#include "QcaBtUSBDevice.hpp"
#include "QcaBtPayload.hpp"
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSNumber.h>
#include <string.h>

#define super IOService
OSDefineMetaClassAndStructors(QcaBtUSBDevice, IOService)

namespace {
constexpr UInt16 kLiteOnVendor = 0x04ca;
constexpr UInt16 kCSRVendor = 0x0a12;

UInt64 numberProperty(IORegistryEntry *entry, const char *key) {
    OSObject *value = entry->copyProperty(key);
    auto *number = OSDynamicCast(OSNumber, value);
    UInt64 result = number ? number->unsigned64BitValue() : 0;
    OSSafeReleaseNULL(value);
    return result;
}

bool publishCompatibilityID(IOService *service) {
    if (service->isInactive() || numberProperty(service, "idProduct") != 0x3015) {
        return false;
    }
    const auto vendor = numberProperty(service, "idVendor");
    if (vendor == kCSRVendor) {
        return numberProperty(service, "QcaBtMacOriginalVendor") == kLiteOnVendor;
    }
    return vendor == kLiteOnVendor &&
           service->setProperty("QcaBtMacOriginalVendor", kLiteOnVendor, 16) &&
           service->setProperty("idVendor", kCSRVendor, 16);
}

// Opt-in for one port only. Keep USB matching and firmware selection on the
// physical descriptor. Publish the compatibility ID only after verification.
void configureUSBIdentity(IOUSBHostDevice *dev, UInt64 location) {
    if (!location || numberProperty(dev, "locationID") != location ||
        numberProperty(dev, "QcaBtMacRomVersion") != 0x302) {
        return;
    }
    const auto *desc = dev->getDeviceDescriptor();
    if (!desc || desc->idVendor != kLiteOnVendor || desc->idProduct != 0x3015 ||
        desc->bDeviceClass != 0xe0 || desc->bDeviceSubClass != 1 || desc->bDeviceProtocol != 1) {
        return;
    }
    if (!publishCompatibilityID(dev)) {
        dev->setProperty("QcaBtMacCompatibility", "host_failed");
        return;
    }

    // Older USB clients enumerate the separate AppleUSBDevice service.
    // Require the reverse link as well so a stale ID cannot affect another port.
    bool legacyUpdated = false;
    const auto legacyID = numberProperty(dev, "IOServiceLegacyMatchingRegistryID");
    if (legacyID) {
        if (auto *match = IOService::registryEntryIDMatching(legacyID)) {
            if (auto *legacy = IOService::copyMatchingService(match)) {
                if (numberProperty(legacy, "AppleUSBAlternateServiceRegistryID") == dev->getRegistryEntryID() &&
                    numberProperty(legacy, "locationID") == location) {
                    legacyUpdated = publishCompatibilityID(legacy);
                }
                legacy->release();
            }
            match->release();
        }
    }
    dev->setProperty("QcaBtMacCompatibility", legacyUpdated ? "host_and_legacy" : "host_only");
}
} // namespace

IOService *QcaBtUSBDevice::probe(IOService *provider, SInt32 *score) {
    if (!super::probe(provider, score)) {
        return nullptr;
    }
    auto *dev = OSDynamicCast(IOUSBHostDevice, provider);
    if (!dev) {
        return nullptr;
    }
    if (dev->getProperty("FirmwareLoaded") == kOSBooleanTrue) {
        return nullptr;
    }
    if (const char *name = dev->getName(); name && strcmp(name, "Bluetooth USB Host Controller") == 0) {
        return nullptr;
    }
    if (score) {
        *score += 5000;
    }
    return this;
}

bool QcaBtUSBDevice::openDeviceWithRetry(IOUSBHostDevice *dev, int maxAttempts, UInt32 delayMs) {
    for (int attempt = 0; attempt < maxAttempts; ++attempt) {
        if (isInactive() || dev->isInactive()) {
            return false;
        }
        if (dev->open(this)) {
            return true;
        }
        if (attempt + 1 < maxAttempts) {
            IOSleep(delayMs);
        }
    }
    return false;
}

void QcaBtUSBDevice::registerUnregisteredInterfaces(IOUSBHostDevice *dev) {
    if (!dev) {
        return;
    }
    if (OSIterator *it = dev->getChildIterator(gIOServicePlane)) {
        OSObject *obj = nullptr;
        while ((obj = it->getNextObject()) != nullptr) {
            auto *iface = OSDynamicCast(IOUSBHostInterface, obj);
            if (iface && !iface->isInactive() && !(iface->getState() & kIOServiceRegisteredState)) {
                iface->registerService();
            }
        }
        it->release();
    }
}

IOReturn QcaBtUSBDevice::sendVendorRead(IOUSBHostDevice *dev, UInt8 request, void *buffer, UInt16 length) {
    if (isInactive() || dev->isInactive()) {
        return kIOReturnNoDevice;
    }
    StandardUSB::DeviceRequest req{};
    req.bmRequestType = StandardUSB::kDeviceRequestDirectionIn |
                        StandardUSB::kDeviceRequestTypeVendor |
                        StandardUSB::kDeviceRequestRecipientDevice;
    req.bRequest      = request;
    req.wValue        = 0;
    req.wIndex        = 0;
    req.wLength       = length;

    uint32_t transferred = 0;
    IOReturn ret = dev->deviceRequest(this, req, buffer, transferred, kReadTimeoutMs);
    if (ret != kIOReturnSuccess) {
        IOLog("QcaBtMac: vendor read 0x%02x failed (0x%08x)\n", request, ret);
        return ret;
    }
    if (transferred != length) {
        IOLog("QcaBtMac: vendor read 0x%02x short transfer (%u/%u)\n", request, transferred, length);
        return kIOReturnUnderrun;
    }
    return kIOReturnSuccess;
}

template <UInt16 headerSize>
IOReturn QcaBtUSBDevice::downloadBlob(IOUSBHostDevice *dev, IOUSBHostPipe *bulkOutPipe,
                                      const UInt8 *data, UInt32 size, const char *label) {
    if (!data || size <= headerSize || !bulkOutPipe) {
        return kIOReturnBadArgument;
    }

    if (isInactive() || dev->isInactive()) {
        return kIOReturnNoDevice;
    }
    IOBufferMemoryDescriptor *memDesc =
        IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kIODirectionOut, kMaxChunkSize);
    if (!memDesc) {
        return kIOReturnNoMemory;
    }

    if (memDesc->prepare() != kIOReturnSuccess) {
        memDesc->release();
        return kIOReturnNoMemory;
    }

    UInt8 hdrBuf[headerSize];
    memcpy(hdrBuf, data, headerSize);

    StandardUSB::DeviceRequest req{};
    req.bmRequestType = StandardUSB::kDeviceRequestDirectionOut |
                        StandardUSB::kDeviceRequestTypeVendor |
                        StandardUSB::kDeviceRequestRecipientDevice;
    req.bRequest      = kQcaPatchUpdate;
    req.wValue        = 0;
    req.wIndex        = 0;
    req.wLength       = headerSize;

    uint32_t transferred = 0;
    IOReturn ret = dev->deviceRequest(this, req, hdrBuf, transferred, kControlTimeoutMs);
    if (ret != kIOReturnSuccess || transferred != headerSize) {
        memDesc->complete();
        memDesc->release();
        IOLog("QcaBtMac: %s header failed (err=0x%08x, sent=%u)\n", label, ret, transferred);
        return (ret == kIOReturnSuccess) ? kIOReturnUnderrun : ret;
    }

    IOSleep(20);

    UInt8 *bulkBuf = static_cast<UInt8 *>(memDesc->getBytesNoCopy());
    UInt32 offset = headerSize;

    while (offset < size) {
        UInt32 chunkLen = size - offset;
        if (chunkLen > kMaxChunkSize) {
            chunkLen = kMaxChunkSize;
        }
        memcpy(bulkBuf, data + offset, chunkLen);

        for (int attempt = 0; attempt < 2; ++attempt) {
            if (isInactive() || dev->isInactive()) {
                ret = kIOReturnNoDevice;
                break;
            }
            transferred = 0;
            ret = bulkOutPipe->io(memDesc, chunkLen, transferred, kControlTimeoutMs);
            if (ret == kIOReturnSuccess && transferred == chunkLen) {
                break;
            }
            if (ret == kIOReturnSuccess) {
                ret = kIOReturnUnderrun;
            }
            const UInt32 retU32 = static_cast<UInt32>(ret);
            // A partially accepted chunk cannot safely be replayed.
            if (!attempt && !transferred &&
                (retU32 == 0xe0005000u /* kUSBHostReturnPipeStalled */ || retU32 == 0xe000404fu /* kIOUSBPipeStalled */)) {
                IOReturn clrRet = bulkOutPipe->clearStall(true);
                IOLog("QcaBtMac: %s chunk stall/err=0x%08x at %u/%u, clearStall=0x%08x\n",
                      label, ret, offset, size, clrRet);
                if (clrRet != kIOReturnSuccess) {
                    break;
                }
                IOSleep(10);
                continue;
            }
            break;
        }

        if (ret != kIOReturnSuccess) {
            IOLog("QcaBtMac: %s bulk chunk failed at %u/%u (err=0x%08x, sent=%u)\n",
                  label, offset, size, ret, transferred);
            break;
        }
        offset += chunkLen;
    }

    memDesc->complete();
    memDesc->release();

    if (ret == kIOReturnSuccess) {
        IOSleep(20);
        IOLog("QcaBtMac: uploaded %s (%u bytes)\n", label, size);
    }
    return ret;
}

IOReturn QcaBtUSBDevice::waitForStatus(IOUSBHostDevice *dev, UInt8 required, UInt8 &status) {
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (attempt) {
            IOSleep(50);
        }
        UInt8 sample = 0;
        IOReturn ret = sendVendorRead(dev, kQcaCheckStatus, &sample, sizeof(sample));
        if (ret == kIOReturnSuccess) {
            status = sample;
            if ((sample & required) == required) {
                return kIOReturnSuccess;
            }
        } else if (ret == kIOReturnNoDevice || attempt == 4) {
            return ret;
        }
    }
    return kIOReturnTimeout;
}

bool QcaBtUSBDevice::initializeController(IOUSBHostDevice *dev, bool wake) {
    if (!openDeviceWithRetry(dev, 5, 20)) {
        // USB interfaces may share a session. Check for another owner only
        // after a normal open fails, and never take the device by force.
        const bool busy = wake && !dev->isInactive() && dev->isOpen();
        dev->setProperty(wake ? "QcaBtMacWake" : "QcaBtMacStage", busy ? "in_use" : "open_failed");
        return false;
    }
    const bool ready = ensureFirmwareLoaded(dev, wake);
    dev->close(this);
    if (!ready || isInactive() || dev->isInactive()) {
        if (wake) {
            dev->setProperty("QcaBtMacWake", "failed");
        }
        return false;
    }
    configureUSBIdentity(dev, numberProperty(this, "QcaBtMacCompatibilityLocation"));
    registerUnregisteredInterfaces(dev);
    return true;
}

bool QcaBtUSBDevice::ensureFirmwareLoaded(IOUSBHostDevice *dev, bool wake) {
    char diag[160];
    if (!dev->getConfigurationDescriptor()) {
        const auto *cfg = dev->getConfigurationDescriptor(0);
        // Defer matching until the firmware is verified and EP0 is released.
        IOReturn result = cfg ? dev->setConfiguration(cfg->bConfigurationValue, false) : kIOReturnNotFound;
        if (result != kIOReturnSuccess) {
            snprintf(diag, sizeof(diag), "configuration_err=0x%08x", result);
            dev->setProperty("QcaBtMacStage", diag);
            return false;
        }
        IOSleep(15);
    }

    QcaVersion ver{};
    IOReturn ret = kIOReturnError;
    for (int attempt = 0; attempt < 5; ++attempt) {
        ret = sendVendorRead(dev, kQcaGetTargetVersion, &ver, sizeof(ver));
        if (ret == kIOReturnSuccess || ret == kIOReturnNoDevice || attempt == 4) {
            break;
        }
        IOSleep(30);
    }

    if (ret != kIOReturnSuccess) {
        snprintf(diag, sizeof(diag), "getTargetVer_err=0x%08x", ret);
        dev->setProperty("QcaBtMacStage", diag);
        return false;
    }

    IOLog("QcaBtMac: target rom=0x%08x build=0x%08x\n", ver.romVersion, ver.buildVersion);
    dev->setProperty("QcaBtMacRomVersion", ver.romVersion, 32);
    dev->setProperty("QcaBtMacBuildVersion", ver.buildVersion, 32);

    UInt8 preStatus = 0;
    ret = waitForStatus(dev, 0, preStatus);
    if (ret != kIOReturnSuccess) {
        snprintf(diag, sizeof(diag), "checkStatus_err=0x%08x", ret);
        dev->setProperty("QcaBtMacStage", diag);
        return false;
    }
    dev->setProperty("QcaBtMacPreStatus", preStatus, 32);

    UInt8 postStatus = preStatus;
    QcaVersion postVer = ver;
    bool havePostVersion = true;
    const bool needsUpload = (preStatus & kReady) != kReady;

    if (needsUpload) {
        dev->removeProperty("FirmwareLoaded");
        dev->removeProperty("QcaBtMacPostStatus");
        dev->removeProperty("QcaBtMacPostBuild");
        const auto *profile = QcaBtPayload::selectProfile(ver.romVersion);
        if (!profile) {
            snprintf(diag, sizeof(diag), "no_profile_rom=0x%08x", ver.romVersion);
            dev->setProperty("QcaBtMacStage", diag);
            return false;
        }

        IOUSBHostInterface *iface0 = nullptr;
        if (OSIterator *it = dev->getChildIterator(gIOServicePlane)) {
            OSObject *obj = nullptr;
            while ((obj = it->getNextObject()) != nullptr) {
                auto *cand = OSDynamicCast(IOUSBHostInterface, obj);
                const auto *descriptor = cand ? cand->getInterfaceDescriptor() : nullptr;
                if (descriptor && descriptor->bInterfaceNumber == 0 && !cand->isInactive()) {
                    iface0 = cand;
                    iface0->retain();
                    break;
                }
            }
            it->release();
        }

        if (!iface0 || !iface0->open(this)) {
            if (iface0) {
                iface0->release();
            }
            dev->setProperty("QcaBtMacStage", "iface0_open_failed");
            return false;
        }

        const auto *cfg = iface0->getConfigurationDescriptor();
        const auto *iface = iface0->getInterfaceDescriptor();
        const StandardUSB::EndpointDescriptor *ep = nullptr;
        while (cfg && iface && (ep = StandardUSB::getNextEndpointDescriptor(cfg, iface, ep))) {
            if ((ep->bEndpointAddress & 0x80) == 0 && (ep->bmAttributes & 0x03) == 0x02) {
                break;
            }
        }

        IOUSBHostPipe *bulkOutPipe = ep ? iface0->copyPipe(ep->bEndpointAddress) : nullptr;
        if (!bulkOutPipe) {
            iface0->close(this);
            iface0->release();
            dev->setProperty("QcaBtMacStage", "bulk_out_unavailable");
            return false;
        }

        const char *step = "rampatch";
        if (!(preStatus & kQcaPatchUpdated)) {
            ret = downloadBlob<kRampatchHeaderSize>(dev, bulkOutPipe, profile->rampatch,
                                                     profile->rampatchSize, step);
            if (ret == kIOReturnSuccess) {
                step = "verify_rampatch";
                ret = waitForStatus(dev, kQcaPatchUpdated, postStatus);
            }
        }
        if (ret == kIOReturnSuccess && !(postStatus & kQcaSysCfgUpdated)) {
            step = "nvm";
            ret = downloadBlob<kNvmHeaderSize>(dev, bulkOutPipe, profile->nvm,
                                                profile->nvmSize, step);
        }
        bulkOutPipe->release();
        iface0->close(this);
        iface0->release();

        if (ret == kIOReturnSuccess) {
            // Rome enters HCI mode automatically. Leave HCI commands to bluetoothd.
            IOSleep(250);
            step = "verify_firmware";
            ret = waitForStatus(dev, kReady, postStatus);
        }
        if (ret != kIOReturnSuccess) {
            dev->setProperty("QcaBtMacPostStatus", postStatus, 32);
            snprintf(diag, sizeof(diag), "%s_err=0x%08x_status=0x%x", step, ret, postStatus);
            dev->setProperty("QcaBtMacStage", diag);
            return false;
        }
        havePostVersion = sendVendorRead(dev, kQcaGetTargetVersion, &postVer,
                                         sizeof(postVer)) == kIOReturnSuccess;
    }

    dev->setProperty("QcaBtMacPostStatus", postStatus, 32);
    if (havePostVersion) {
        dev->setProperty("QcaBtMacPostBuild", postVer.buildVersion, 32);
        snprintf(diag, sizeof(diag), "ok_rom=0x%x_pre=0x%x_post=0x%x_bld=0x%x",
                 ver.romVersion, preStatus, postStatus, postVer.buildVersion);
    } else {
        snprintf(diag, sizeof(diag), "ok_rom=0x%x_pre=0x%x_post=0x%x_bld=unknown",
                 ver.romVersion, preStatus, postStatus);
    }
    dev->setProperty("FirmwareLoaded", true);
    dev->setName("Bluetooth USB Host Controller");
    dev->setProperty("QcaBtMacStage", diag);
    if (wake) {
        dev->setProperty("QcaBtMacWake", needsUpload ? "recovered" : "intact");
        if (needsUpload) {
            dev->setProperty("QcaBtMacWakeRecoveries", ++_wakeRecoveries, 32);
        }
    }
    return true;
}

IOReturn QcaBtUSBDevice::powerMessage(void *target, void *, UInt32 message, IOService *, void *, vm_size_t) {
    auto *self = static_cast<QcaBtUSBDevice *>(target);
    if (self->isInactive()) {
        return kIOReturnSuccess;
    }
    if (message == kIOMessageSystemWillSleep) {
        self->_wakeState.willSleep();
    } else if (message == kIOMessageSystemWillNotSleep) {
        self->_wakeState.cancelled();
    } else if (message == kIOMessageSystemHasPoweredOn) {
        const auto action = self->_wakeState.poweredOn();
        if (action == QcaBtWake::Action::Check) {
            // Never block the root domain on synchronous USB transfers.
            thread_call_enter(self->_wakeCall);
        } else if (action == QcaBtWake::Action::VerifiedOnAttach) {
            self->_device->setProperty("QcaBtMacWake", "verified_on_attach");
        }
    }
    return kIOReturnSuccess;
}

void QcaBtUSBDevice::checkWake(thread_call_param_t target, thread_call_param_t) {
    auto *self = static_cast<QcaBtUSBDevice *>(target);
    auto *dev = self->_device;
    if (!self->isInactive() && !dev->isInactive()) {
        dev->setProperty("QcaBtMacWake", "checking");
        self->initializeController(dev, true);
    }
}

bool QcaBtUSBDevice::start(IOService *provider) {
    if (!super::start(provider)) {
        return false;
    }

    auto *dev = OSDynamicCast(IOUSBHostDevice, provider);
    if (!dev) {
        return false;
    }

    if (!initializeController(dev, false)) {
        return false;
    }
    _device = dev;
    dev->retain();
    dev->setProperty("QcaBtMacWakeRecoveries", 0ULL, 32);
    _wakeCall = thread_call_allocate_with_options(checkWake, this, THREAD_CALL_PRIORITY_KERNEL,
                                                  THREAD_CALL_OPTIONS_ONCE);
    if (_wakeCall) {
        _wakeNotifier = registerSleepWakeInterest(powerMessage, this);
    }
    dev->setProperty("QcaBtMacWake", _wakeNotifier ? "armed" : "unavailable");
    return true;
}

void QcaBtUSBDevice::stop(IOService *provider) {
    if (_wakeNotifier) {
        _wakeNotifier->remove();
        _wakeNotifier = nullptr;
    }
    if (_wakeCall) {
        thread_call_cancel_wait(_wakeCall);
        thread_call_free(_wakeCall);
        _wakeCall = nullptr;
    }
    OSSafeReleaseNULL(_device);
    super::stop(provider);
}

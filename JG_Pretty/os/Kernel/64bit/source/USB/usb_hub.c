/*
*  license and disclaimer for the use of this source code as per statement below
*  Lizenz und Haftungsausschluss f占� die Verwendung dieses Sourcecodes siehe unten
*/

#include "usb_hub.h"
#include "usb_hc.h"
#include "usb.h"
#include "xhci.h"
#include "array.h"
#include "../Synchronization.h"
#include "../DynamicMemory.h"
#include "../task.h"

static list_t hubs = list_init();
static MUTEX mutex = {
		 .qwTaskID = TASK_INVALIDID,
		 .dwLockCount = 0,
		 .bLockFlag = FALSE
};

//static void usb_showHubPortStatus(usb_device_t* device);


static uint8_t usb_getHubDepth(usb_device_t* device)
{
    uint8_t depth = 0;
    hc_port_t* p = (device && device->port) ? (hc_port_t*)device->port->data : 0;
    while (p && p->parentHub != 0 && depth < 5)
    {
        depth++;
        p = (p->parentHub->port) ? (hc_port_t*)p->parentHub->port->data : 0;
    }
    return depth;
}

static bool usb_tryGetHubDescriptor(usb_device_t* device, usb_hubDescriptor_t* hd, uint8_t descType, uint16_t len)
{
    MemSet(hd, 0, sizeof(usb_hubDescriptor_t));
    bool ok = usb_controlIn(device, hd, GET_HUB, GET_DESCRIPTOR, descType, 0, 0, len);
    DebugLog_Write("HUB", "GET_DESC vid=0x%X pid=0x%X spec=0x%X spd=%u dt=0x%X len=%u ok=%u -> bLen=%u bType=%u ports=%u pwr=%u",
                   device->vendor, device->product, device->usbSpec, (unsigned)device->speed,
                   descType, len, ok ? 1U : 0U, hd->length, hd->descriptorType, hd->numberPorts, hd->pwrOn2PwrGood);
    return (ok && hd->length >= 7 && hd->numberPorts > 0);
}

static bool usb_getHubDescriptor(usb_device_t* device)
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: GET_HUB_DESCRIPTOR");
  #endif

    usb_hubDescriptor_t* hd = &(((usb_hub_t*)device->hub)->hubDesc);
    bool isSS = (device->speed == USB_SUPERSPEED || device->usbSpec >= 0x0300);

    if (isSS)
    {
        uint8_t depth = usb_getHubDepth(device);
        usb_controlSet(device, SET_HUB, SET_HUB_DEPTH, 0, depth, 0);
    }

    uint8_t descType = isSS ? 0x2A : 0x29;
    bool success = false;
    if (!isSS)
        success = usb_tryGetHubDescriptor(device, hd, 0x29, 7);
    if (!success)
        success = usb_tryGetHubDescriptor(device, hd, descType, 9);
    if (!success && isSS)
        success = usb_tryGetHubDescriptor(device, hd, 0x29, 9);
    if (!success)
        success = usb_tryGetHubDescriptor(device, hd, 0x29, 7);
    if (!success)
        success = usb_tryGetHubDescriptor(device, hd, 0x29, 15);
    if (!success && hd->numberPorts == 0)
    {
        // Safe fallback: if hub descriptor transfer returned 0 ports, probe up to 4 ports
        hd->numberPorts = 4;
        hd->pwrOn2PwrGood = 50;
        success = true;
        DebugLog_Write("HUB", "FALLBACK_4PORTS vid=0x%X pid=0x%X", device->vendor, device->product);
    }

    if (success)
    {
        if (hd->numberPorts > 16) hd->numberPorts = 16;
        Printf("\nNumber of Ports:  %u (SS=%u)\n", hd->numberPorts, isSS ? 1 : 0);
    }
    else
    {
        Printf("\nTransfer not successful!");
    }

    return success;
}

static usb_speed_t usb_hubDetectPortSpeed(usb_device_t* hubDev, const portStatusAndChange_t* st)
{
    if (hubDev && (hubDev->speed == USB_SUPERSPEED || hubDev->usbSpec >= 0x0300))
        return USB_SUPERSPEED;
    if (st->lowSpeedDevAttached)
        return USB_LOWSPEED;
    if (st->hiSpeedDevAttached)
        return USB_HIGHSPEED;
    return USB_FULLSPEED;
}

static bool usb_hubWaitPortReset(usb_device_t* device, uint8_t port, portStatusAndChange_t* outStatus)
{
    usb_setPortFeature(device, PORT_RESET, 0, port);
    for (int t = 0; t < 30; t++)
    {
        Sleep(10);
        if (usb_getPortStatus(device, port, outStatus))
        {
            if (!outStatus->reset && (!outStatus->currentConnectStatus || outStatus->portEnabledDisabled))
                break;
        }
    }
    usb_clearPortFeature(device, C_PORT_RESET, port);
    if (device->speed == USB_SUPERSPEED || device->usbSpec >= 0x0300)
        usb_clearPortFeature(device, C_PORT_BH_PORT_RESET, port);
    usb_clearPortFeature(device, C_PORT_CONNECTION, port);
    return usb_getPortStatus(device, port, outStatus) && outStatus->currentConnectStatus && outStatus->portEnabledDisabled;
}

void usb_setupHub(usb_device_t* device)
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: SETUP_HUB");
  #endif

    Printf("\nThis is a hub.");

    // init usb_hub_t
    usb_hub_t* hub = AllocateMemory(sizeof(usb_hub_t));
    MemSet(hub, 0, sizeof(usb_hub_t));
    device->hub = hub;
    hub->device = device;

    // Get interrupt endpoint
    hub->endpointInterrupt = 0;
    element* el;

    for (el = device->endpoints.head; el; el = el->next)
    {
        usb_endpoint_t* ep = el->data;
        if (ep->type == EP_INTERRUPT)
        {
            hub->endpointInterrupt = ep;
            break;
        }
    }

    bool success = usb_getHubDescriptor(device);
    if (!success) {
        Printf("\nHubDescriptor could not be read!");
        return;
    }
    Printf("\nThe hub owns %u downstream ports.",  hub->hubDesc.numberPorts);

    if (device->port && device->port->type == &USB_XHCI)
        xhci_configureHubSlot(device, hub->hubDesc.numberPorts, (uint8_t)hub->hubDesc.ttThinkTime, (device->usbProtocol == 2) ? 1 : 0);

    usb_getHubStatus(device);
    uint8_t j=1;
    // Power on all downstream ports first, then wait once for power-good
    for (j=1; j<=hub->hubDesc.numberPorts; j++)
    {
        uint8_t num = hc_addHubPort(device, j);
        hub->portNumber[j-1] = num;
        usb_setPortFeature(device, PORT_POWER, 0, j);
    }
    uint32_t pwrWait = (uint32_t)hub->hubDesc.pwrOn2PwrGood * 2U;
    if (pwrWait < 50U) pwrWait = 50U;
    if (pwrWait > 250U) pwrWait = 250U;
    Sleep(pwrWait);

    for (j=1; j<=hub->hubDesc.numberPorts; j++)
    {
        portStatusAndChange_t portStatusAndChange;
        bool stOk = usb_getPortStatus(device, j, &portStatusAndChange);
        if (stOk && !portStatusAndChange.portPower)
        {
            usb_setPortFeature(device, PORT_POWER, 0, j);
            Sleep(20);
            stOk = usb_getPortStatus(device, j, &portStatusAndChange);
        }
        DebugLog_Write("HUB", "PORT_STAT p=%u ok=%u conn=%u en=%u pwr=%u ls=%u hs=%u",
                       j, stOk ? 1U : 0U,
                       stOk ? portStatusAndChange.currentConnectStatus : 0U,
                       stOk ? portStatusAndChange.portEnabledDisabled : 0U,
                       stOk ? portStatusAndChange.portPower : 0U,
                       stOk ? portStatusAndChange.lowSpeedDevAttached : 0U,
                       stOk ? portStatusAndChange.hiSpeedDevAttached : 0U);
        if (!stOk || !portStatusAndChange.currentConnectStatus)
        {
            continue;
        }

        uint8_t num = hub->portNumber[j-1];
        if (usb_hubWaitPortReset(device, j, &portStatusAndChange))
        {
            usb_speed_t devSpeed = usb_hubDetectPortSpeed(device, &portStatusAndChange);
            DebugLog_Write("HUB", "PORT_ENUM p=%u num=%u spd=%u", j, num, (unsigned)devSpeed);

          #ifdef _USB_HUB_DIAGNOSIS_
            Printf("\nEnumerating now device at port %u as: %u (speed=%u)\n", j, num, devSpeed);
          #endif
            hc_setupHubChildDevice(((hc_port_t*)device->port->data)->hc, num, devSpeed, device, j);
            Sleep(20);
        }
    }

    //usb_pollInterruptInTransfer(hub->device, hub->endpointInterrupt, 1);

    Lock(&mutex);
    list_append(&hubs, hub->device);
  #ifdef _USB_HUB_DIAGNOSIS_
    list_show(&hubs);
  #endif
    Unlock(&mutex);
}

void usb_destroyHub(usb_device_t* device)
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: DESTROY_HUB");
  #endif

    usb_hub_t* hub = (usb_hub_t*)device->hub;
    if (!hub) // enumeration failed before usb_setupHub(), or already destroyed
        return;

    Lock(&mutex);
    list_delete(&hubs, list_find(&hubs, device)); // take device out of watchdog list
    Unlock(&mutex);

  #ifdef _USB_HUB_DIAGNOSIS_
    list_show(&hubs);
  #endif

    hc_t* hc = ((hc_port_t*)device->port->data)->hc;

    uint8_t j=1;
    for (j=1; j<=hub->hubDesc.numberPorts; j++)
    {
        uint8_t num = hub->portNumber[j - 1];
        if (num > 0)
        {
            hc_detachHubChildDevice(hc, num);
            hc_destroyPort(hc, num);
        }
    }

    device->hub = 0;
    FreeMemory(hub); // usb_hub_t
}

bool usb_clearHubFeature(usb_device_t* device, uint8_t feature)
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: ClearHubFeature");
  #endif

    bool success = usb_controlSet(device, SET_HUB, CLEAR_FEATURE, 0, feature, 0); // check hi/lo val

    if (success)
    {
        //...
    }
    else
    {
        Printf("\nClearHubFeature: Transfer not successful!");
    }

    return success;
}

bool usb_clearPortFeature(usb_device_t* device, uint8_t feature, uint8_t port) // The port number must be a valid port number for that hub, greater than zero.
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: ClearPortFeature");
  #endif

    bool success = usb_controlSet(device, SET_PORT, CLEAR_FEATURE, 0, feature, port); // check hi/lo val and wIndex

    if (success)
    {
        //...
    }
    else
    {
        Printf("\nClearPortFeature: Transfer not successful!");
    }

    return success;
}

bool usb_clearTTBuffer(usb_device_t* device, uint8_t port)
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: ClearTTBuffer");
  #endif
    /*
    If the hub supports a TT per port, then wIndex must specify the port number of the TT that encountered the high-speed errors (e.g., with the busy TT buffer).
    If the hub provides only a single TT, then wIndex must be set to one.
    */

    bool success = usb_controlSet(device, SET_PORT, CLEAR_TT_BUFFER, device->num, 0/*endpoint*/, port);

    if (success)
    {
        //...
    }
    else
    {
        Printf("\nClearTTBuffer: Transfer not successful!");
    }

    return success;
}

bool usb_getHubStatus(usb_device_t* device)
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: GetHubStatus");
  #endif

    bool success = usb_controlIn(device, &((usb_hub_t*)device->hub)->status, GET_HUB, GET_STATUS, 0, 0, 0, 4);

    if (success)
    {
      #ifdef _USB_HUB_DIAGNOSIS_
        Printf("\nStatus/Change: LocalPowerSource: %u, Over-current condition: %u,\nLPS change: %u, OC change: %u",
            ((usb_hub_t*)device->hub)->status.localPowerSource,
            ((usb_hub_t*)device->hub)->status.overCurrent,
            ((usb_hub_t*)device->hub)->status.localPowerStatusChange,
            ((usb_hub_t*)device->hub)->status.overCurrentChange);
      #endif
    }
    else
    {
        Printf("\nGetHubStatus: Transfer not successful!");
    }

    return success;
}

bool usb_getPortStatus(usb_device_t* device, uint8_t port, portStatusAndChange_t* portStatusAndChange)
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: GetPortStatus");
  #endif

    bool success = usb_controlIn(device, portStatusAndChange, GET_PORT, GET_STATUS, 0, 0, port, 4);

    if (success)
    {
        // ...
    }
    else
    {
        Printf("\nGetPortStatus: Transfer not successful!");
    }

    return success;
}

bool usb_isHubPortConnected(usb_device_t* device, uint8_t port)
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: isHubPortEnabled");
  #endif

    portStatusAndChange_t portStatusAndChange;

    bool success = usb_controlIn(device, &portStatusAndChange, GET_PORT, GET_STATUS, 0, 0, port, 4);

    if (success)
    {
        return (bool)portStatusAndChange.currentConnectStatus;
    }
    else
    {
        Printf("\nisHubPortConnected - GetPortStatus: Transfer not successful!");
    }
    return false;
}

bool usb_getTTState(usb_device_t* device, uint8_t TT_flags, uint8_t port) // for vendor specific Debugging
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: GetTTState");
  #endif
    /*
    The TT_Flags bits 7..0 are reserved for future USB definition and must be set to zero. <== loVal
    The TT_Flags bits 15..8 are for vendor specific usage. <== hiVal
    */

    uint32_t TTstate = 0; // Bits 15..0 are reserved for future USB definition and must be set to zero.
                          // Bits 31..16 are for vendor specific usage.

    bool success = usb_controlIn(device, &TTstate, GET_PORT, GET_TT_STATE, TT_flags, 0, port, 4);

    if (success)
    {
        //...
    }
    else
    {
        Printf("\nGetTTState: Transfer not successful!");
    }

    return success;
}

bool usb_resetTT(usb_device_t* device, uint8_t port)
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: ResetTT");
  #endif
    /*
    If the hub supports multiple TTs, then wIndex must specify the port number of the TT that is to be reset.
    If the hub provides only a single TT, then Port must be set to one.
    For a single TT Hub, the Hub can ignore the Port number.
    */
    bool success = usb_controlSet(device, SET_PORT, RESET_TT, 0, 0, port);

    if (success)
    {
        //...
    }
    else
    {
        Printf("\nResetTT: Transfer not successful!");
    }

    return success;
}

bool usb_setHubDescriptor(usb_device_t* device, uint8_t* hdData, uint8_t hdLength) // write hd in once
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: SetHubDescriptor");
  #endif

    bool success = usb_controlOut(device, hdData, SET_HUB, SET_DESCRIPTOR, 0x29, 0, 0, hdLength);

    if (success)
    {
        //...
    }
    else
    {
        Printf("\nSetHubDescriptor: Transfer not successful!");
    }

    return success;
}

bool usb_setHubFeature(usb_device_t* device, uint8_t feature) // refer to Table 11-17 for the feature selector definitions
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: SetHubFeature");
  #endif

    bool success = usb_controlSet(device, SET_HUB, SET_FEATURE, 0, feature, 0);

    if (success)
    {
        //...
    }
    else
    {
        Printf("\nSetHubFeature: Transfer not successful!");
    }

    return success;
}

bool usb_setPortFeature(usb_device_t* device, uint8_t feature, uint8_t selector, uint8_t port)
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: SetPortFeature");
  #endif

    bool success = usb_controlSet(device, SET_PORT, SET_FEATURE, 0, feature, selector << 8 | port);

    if (success)
    {
      #ifdef _USB_TRANSFER_DIAGNOSIS_
        Printf("\nSetPortFeature: Transfer successful! Hub-Port: %u Feature: %u", port, feature);
      #endif
    }
    else
    {
        Printf("\nSetPortFeature: Transfer not successful! Feature: %u", feature);
    }

    return success;
}

bool usb_stopTT(usb_device_t* device, uint8_t port) // Restart a TT after a Stop_TT request via the Reset_TT request.
{
  #ifdef _USB_TRANSFER_DIAGNOSIS_
    Printf("\n\nUSB: StopTT");
  #endif

    bool success = usb_controlSet(device, SET_PORT, STOP_TT, 0, 0, port);

    if (success)
    {
        //...
    }
    else
    {
        Printf("\nStopTT: Transfer not successful!");
    }

    return success;
}


void usb_hubWatchdog(void)
{
    Lock(&mutex);
    element* elem ;
    for (elem = hubs.head; elem; elem = elem->next)
    {
        usb_device_t* device = (usb_device_t*)elem->data;
        usb_hub_t* hub = (usb_hub_t*)device->hub;

        /*
        bool retVal = usb_getHubStatus(device);
        if (!retVal) // no successful transfer
        {
            usb_destroyHub(device);
            return;
        }
        */
        uint8_t j;
        for (j=1; j<=hub->hubDesc.numberPorts; j++)
        {
            // check hub ports
            portStatusAndChange_t portStatusAndChange;
            if (!usb_getPortStatus(device, j, &portStatusAndChange))
                continue;

            hc_t* hc = ((hc_port_t*)device->port->data)->hc;
            uint8_t portNumber = hub->portNumber[j-1];
            hc_port_t* port = hc_getPort(hc, portNumber);
            if (!port) continue;

            bool val = portStatusAndChange.currentConnectStatus != 0;
            bool change = portStatusAndChange.connectStatusChange != 0;
            bool topologyChanged = false;

            if (change)
                usb_clearPortFeature(device, C_PORT_CONNECTION, j);
            if (change || !val)
                port->probeAttempts = 0;

            // Detached, or unplugged and plugged in again between two polls
            if (port->connected && (!val || change))
            {
                Printf("\nDevice detached at hub port: %u", j);
                hc_detachHubChildDevice(hc, portNumber);
                topologyChanged = true;
            }

            // Attached; give up after three failed enumerations until the next replug
            if (val && !port->connected && port->probeAttempts < 3)
            {
                port->probeAttempts++;
                usb_delayMs(100); // connect debounce (USB 2.0 7.1.7.3)
                if (usb_hubWaitPortReset(device, j, &portStatusAndChange))
                {
                    usb_speed_t speed = usb_hubDetectPortSpeed(device, &portStatusAndChange);
                    hc_setupHubChildDevice(hc, portNumber, speed, device, j);
                }
                topologyChanged = true;
            }

            // A nested hub may have been added to or freed from "hubs": do not keep
            // iterating over it. The remaining ports are handled by the next poll.
            if (topologyChanged)
            {
                Unlock(&mutex);
                return;
            }
        }
    }
    Unlock(&mutex);
}

/*
void usb_showHubPortStatus(usb_device_t* device)
{
    usb_hub_t* hub = (usb_hub_t*)device->data;

    for (uint8_t j=1; j<=hub->hubDesc.numberPorts; j++)
    {
        // check hub ports
        portStatusAndChange_t portStatusAndChange;
        usb_getPortStatus(device, j, &portStatusAndChange);
        WaitUsingDirectPIT(50);

        Printf("\nport:%u  CS:%u CSC:%u  LS:%u HS:%u",
            j,
            portStatusAndChange.currentConnectStatus,
            portStatusAndChange.connectStatusChange,
            portStatusAndChange.lowSpeedDevAttached,
            portStatusAndChange.hiSpeedDevAttached  );
    }
}
*/


/*
* Copyright (c) 2013-2015 The PrettyOS Project. All rights reserved.
*
* http://www.prettyos.de
*
* Redistribution and use in source and binary forms, with or without modification,
* are permitted provided that the following conditions are met:
*
* 1. Redistributions of source code must retain the above copyright notice,
*    this list of conditions and the following disclaimer.
*
* 2. Redistributions in binary form must reproduce the above copyright
*    notice, this list of conditions and the following disclaimer in the
*    documentation and/or other materials provided with the distribution.
*
* THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
* ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
* TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
* PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDERS OR
* CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
* EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
* PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS;
* OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
* WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
* OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF
* ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

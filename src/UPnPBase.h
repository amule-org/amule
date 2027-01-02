//
// This file is part of the aMule Project.
//
// Copyright (c) 2004-2011 Marcelo Roberto Jimenez ( phoenix@amule.org )
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
//
// Any parts of this program derived from the xMule, lMule or eMule project,
// or contributed by third-party developers are copyrighted by their
// respective authors.
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301, USA
//

// This define must not conflict with the one in the standard header
#ifndef AMULE_UPNP_H
#define AMULE_UPNP_H

#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <sstream>
#include <utility>

#include "IPv6PinholePolicy.h"
#include "UPnPCompatibility.h"

#include <common/SmartPtr.h> // Needed for CSmartPtr

extern std::string stdEmptyString;

class CUPnPPortMapping
{
private:
	std::string m_port;
	std::string m_protocol;
	std::string m_enabled;
	std::string m_description;
	std::string m_key;

public:
	CUPnPPortMapping(int port = 0,
		const std::string &protocol = stdEmptyString,
		bool enabled = false,
		const std::string &description = stdEmptyString);
	const std::string &getPort() const { return m_port; }
	const std::string &getProtocol() const { return m_protocol; }
	const std::string &getEnabled() const { return m_enabled; }
	const std::string &getDescription() const { return m_description; }
	const std::string &getKey() const { return m_key; }
};

namespace IXML
{
namespace Document
{
IXML_Element *GetRootElement(IXML_Document *doc);
void Free(IXML_Document *doc);
} // namespace Document

namespace Element
{
IXML_Element *GetFirstChild(IXML_Element *parent);
IXML_Element *GetNextSibling(IXML_Element *child);
const DOMString GetTag(IXML_Element *element);
const std::string GetTextValue(IXML_Element *element);
const std::string GetChildValueByTag(IXML_Element *element, const DOMString tag);
IXML_Element *GetFirstChildByTag(IXML_Element *element, const DOMString tag);
IXML_Element *GetNextSiblingByTag(IXML_Element *element, const DOMString tag);
const std::string GetAttributeByTag(IXML_Element *element, const DOMString tag);
} // namespace Element
} // namespace IXML

class CUPnPControlPoint;

template <typename T, char const *XML_ELEMENT_NAME, char const *XML_LIST_NAME>
class CXML_List : public std::map<const std::string, T *>
{
public:
	CXML_List(const CUPnPControlPoint &upnpControlPoint, IXML_Element *parent, const std::string &url);
	~CXML_List();
};

template <typename T, char const *XML_ELEMENT_NAME, char const *XML_LIST_NAME>
CXML_List<T, XML_ELEMENT_NAME, XML_LIST_NAME>::CXML_List(
	const CUPnPControlPoint &upnpControlPoint, IXML_Element *parent, const std::string &url)
{
	IXML_Element *elementList = IXML::Element::GetFirstChildByTag(parent, XML_LIST_NAME);
	unsigned int i = 0;
	for (IXML_Element *element = IXML::Element::GetFirstChildByTag(elementList, XML_ELEMENT_NAME);
		element;
		element = IXML::Element::GetNextSiblingByTag(element, XML_ELEMENT_NAME)) {
		// Add a new element to the element list
		T *upnpElement = new T(upnpControlPoint, element, url);
		(*this)[upnpElement->GetKey()] = upnpElement;
		++i;
	}
	std::ostringstream msg;
	msg << "\n    " << XML_LIST_NAME << ": " << i << " " << XML_ELEMENT_NAME << "s.";
	AddDebugLogLineN(logUPnP, msg);
}

template <typename T, char const *XML_ELEMENT_NAME, char const *XML_LIST_NAME>
CXML_List<T, XML_ELEMENT_NAME, XML_LIST_NAME>::~CXML_List()
{
	typename CXML_List<T, XML_ELEMENT_NAME, XML_LIST_NAME>::iterator it;
	for (it = this->begin(); it != this->end(); ++it) {
		delete (*it).second;
	}
}

extern const char s_argument[];
extern const char s_argumentList[];
extern const char s_action[];
extern const char s_actionList[];
extern const char s_allowedValue[];
extern const char s_allowedValueList[];
extern const char s_stateVariable[];
extern const char s_serviceStateTable[];
extern const char s_service[];
extern const char s_serviceList[];
extern const char s_device[];
extern const char s_deviceList[];

class CUPnPArgument;
typedef CXML_List<CUPnPArgument, s_argument, s_argumentList> ArgumentList;
class CUPnPAction;
typedef CXML_List<CUPnPAction, s_action, s_actionList> ActionList;
class CUPnPStateVariable;
typedef CXML_List<CUPnPStateVariable, s_stateVariable, s_serviceStateTable> ServiceStateTable;
class CUPnPAllowedValue;
typedef CXML_List<CUPnPAllowedValue, s_allowedValue, s_allowedValueList> AllowedValueList;
class CUPnPService;
typedef CXML_List<CUPnPService, s_service, s_serviceList> ServiceList;
class CUPnPDevice;
typedef CXML_List<CUPnPDevice, s_device, s_deviceList> DeviceList;

class CUPnPError
{
private:
	IXML_Element *m_root;
	const std::string m_ErrorCode;
	const std::string m_ErrorDescription;

public:
	CUPnPError(IXML_Document *errorDoc);
	const std::string &getErrorCode() const { return m_ErrorCode; }
	const std::string &getErrorDescription() const { return m_ErrorDescription; }
};

class CUPnPArgument
{
private:
	const std::string m_name;
	const std::string m_direction;
	bool m_retval;
	const std::string m_relatedStateVariable;

public:
	CUPnPArgument(const CUPnPControlPoint &upnpControlPoint,
		IXML_Element *argument,
		const std::string &SCPDURL);
	const std::string &GetName() const { return m_name; }
	const std::string &GetDirection() const { return m_direction; }
	bool GetRetVal() const { return m_retval; }
	const std::string &GetRelatedStateVariable() const { return m_relatedStateVariable; }
	const std::string &GetKey() const { return m_name; }
};

class CUPnPAction
{
private:
	ArgumentList m_ArgumentList;
	const std::string m_name;

public:
	CUPnPAction(
		const CUPnPControlPoint &upnpControlPoint, IXML_Element *action, const std::string &SCPDURL);
	const std::string &GetName() const { return m_name; }
	const std::string &GetKey() const { return m_name; }
	const ArgumentList &GetArgumentList() const { return m_ArgumentList; }
};

class CUPnPAllowedValue
{
private:
	const std::string m_allowedValue;

public:
	CUPnPAllowedValue(const CUPnPControlPoint &upnpControlPoint,
		IXML_Element *allowedValue,
		const std::string &SCPDURL);
	const std::string &GetAllowedValue() const { return m_allowedValue; }
	const std::string &GetKey() const { return m_allowedValue; }
};

class CUPnPStateVariable
{
private:
	AllowedValueList m_AllowedValueList;
	const std::string m_name;
	const std::string m_dataType;
	const std::string m_defaultValue;
	const std::string m_sendEvents;

public:
	CUPnPStateVariable(const CUPnPControlPoint &upnpControlPoint,
		IXML_Element *stateVariable,
		const std::string &URLBase);
	const std::string &GetNname() const { return m_name; }
	const std::string &GetDataType() const { return m_dataType; }
	const std::string &GetDefaultValue() const { return m_defaultValue; }
	const std::string &GetKey() const { return m_name; }
	const AllowedValueList &GetAllowedValueList() const { return m_AllowedValueList; }
};

class CUPnPSCPD
{
private:
	ActionList m_ActionList;
	ServiceStateTable m_ServiceStateTable;
	const std::string m_SCPDURL;

public:
	CUPnPSCPD(const CUPnPControlPoint &upnpControlPoint, IXML_Element *scpd, const std::string &SCPDURL);
	const ActionList &GetActionList() const { return m_ActionList; }
	const ServiceStateTable &GetServiceStateTable() const { return m_ServiceStateTable; }
};

class CUPnPArgumentValue
{
private:
	std::string m_argument;
	std::string m_value;

public:
	CUPnPArgumentValue();
	CUPnPArgumentValue(const std::string &argument, const std::string &value);
	const std::string &GetArgument() const { return m_argument; }
	const std::string &GetValue() const { return m_value; }
	const std::string &SetArgument(const std::string &argument) { return m_argument = argument; }
	const std::string &SetValue(const std::string &value) { return m_value = value; }
};

class CUPnPService
{
private:
	const CUPnPControlPoint &m_UPnPControlPoint;
	const std::string m_serviceType;
	const std::string m_serviceId;
	const std::string m_SCPDURL;
	const std::string m_controlURL;
	const std::string m_eventSubURL;
	std::string m_absSCPDURL;
	std::string m_absControlURL;
	std::string m_absEventSubURL;
	int m_timeout;
	Upnp_SID m_SID;
	CSmartPtr<CUPnPSCPD> m_SCPD;

public:
	CUPnPService(
		const CUPnPControlPoint &upnpControlPoint, IXML_Element *service, const std::string &URLBase);
	~CUPnPService();

	const std::string &GetServiceType() const { return m_serviceType; }
	const std::string &GetServiceId() const { return m_serviceId; }
	const std::string &GetSCPDURL() const { return m_SCPDURL; }
	const std::string &GetAbsSCPDURL() const { return m_absSCPDURL; }
	const std::string &GetControlURL() const { return m_controlURL; }
	const std::string &GetEventSubURL() const { return m_eventSubURL; }
	const std::string &GetAbsControlURL() const { return m_absControlURL; }
	const std::string &GetAbsEventSubURL() const { return m_absEventSubURL; }
	int GetTimeout() const { return m_timeout; }
	void SetTimeout(int t) { m_timeout = t; }
	int *GetTimeoutAddr() { return &m_timeout; }
	char *GetSID() { return m_SID; }
	const char *GetSID() const { return m_SID; }
	void SetSID(const char *s) { memcpy(m_SID, s, sizeof(Upnp_SID)); }
	const std::string &GetKey() const { return m_serviceId; }
	bool IsSubscribed() const { return m_SCPD.get() != NULL; }
	void SetSCPD(CUPnPSCPD *SCPD) { m_SCPD.reset(SCPD); }

	//! Send an action. When resultArg names an output argument, its value is copied into result;
	//! the IGD2 pinhole actions answer with a UniqueID that is the only handle for renewing and
	//! deleting, so a bare success flag would lose it.
	bool Execute(const std::string &ActionName,
		const std::vector<CUPnPArgumentValue> &ArgValue,
		const char *resultArg = nullptr,
		std::string *result = nullptr,
		const std::string *sourceAddress = nullptr) const;
};

class CUPnPDevice
{
private:
	// Please, lock these lists before use
	DeviceList m_DeviceList;
	ServiceList m_ServiceList;

	const std::string m_deviceType;
	const std::string m_friendlyName;
	const std::string m_manufacturer;
	const std::string m_manufacturerURL;
	const std::string m_modelDescription;
	const std::string m_modelName;
	const std::string m_modelNumber;
	const std::string m_modelURL;
	const std::string m_serialNumber;
	const std::string m_UDN;
	const std::string m_UPC;
	std::string m_presentationURL;

public:
	CUPnPDevice(
		const CUPnPControlPoint &upnpControlPoint, IXML_Element *device, const std::string &URLBase);
	const std::string &GetUDN() const { return m_UDN; }
	const std::string &GetDeviceType() const { return m_deviceType; }
	const std::string &GetFriendlyName() const { return m_friendlyName; }
	const std::string &GetPresentationURL() const { return m_presentationURL; }
	const std::string &GetKey() const { return m_UDN; }
};

class CUPnPRootDevice : public CUPnPDevice
{
private:
	const std::string m_URLBase;
	const std::string m_location;
	int m_expires;

public:
	CUPnPRootDevice(const CUPnPControlPoint &upnpControlPoint,
		IXML_Element *rootDevice,
		const std::string &OriginalURLBase,
		const std::string &FixedURLBase,
		const char *location,
		int expires);
	const std::string &GetURLBase() const { return m_URLBase; }
	const std::string &GetLocation() const { return m_location; }
	int GetExpires() const { return m_expires; }
	void SetExpires(int expires) { m_expires = expires; }
};

typedef std::map<std::pair<std::string, bool>, CUPnPRootDevice *> RootDeviceMap;
typedef std::map<const std::string, CUPnPService *> ServiceMap;
typedef std::map<const std::string, CUPnPPortMapping> PortMappingMap;

class CUPnPControlPoint
{
private:
	static CUPnPControlPoint *s_CtrlPoint;
	// upnp stuff
	UpnpClient_Handle m_UPnPClientHandle;
	// Guarded by m_RootDeviceListMutex, which discovery holds across its network I/O.
	RootDeviceMap m_RootDeviceMap;
	// m_ServiceMap and m_ActivePortMappingsMap are guarded by m_ServiceMapMutex. It is held across
	// port mapping actions, on any thread, but not across discovery's other network I/O, so the
	// main thread does not wait for a slow device description. Lock order: m_RootDeviceListMutex
	// first.
	ServiceMap m_ServiceMap;
	PortMappingMap m_ActivePortMappingsMap;
	// Guarded by m_ServiceMapMutex. One entry per pinhole: the request as we made it, the UniqueID
	// the gateway answered with, and when the granted lease runs out. Keyed by PinholeKey().
	struct SIPv6Pinhole
	{
		std::string client;
		unsigned short port;
		int protocol;
		unsigned int lease;
		std::string uniqueId; // Empty until a gateway accepted the pinhole.
		std::chrono::steady_clock::time_point expiry;
		unsigned int refusals = 0; // In a row, for the retry delay.
	};
	std::map<std::string, SIPv6Pinhole> m_IPv6Pinholes;
	// The pinhole the node wants for one protocol. Its own mutex, so the main thread never waits
	// for a SOAP call to set it.
	struct SIPv6PinholeTarget
	{
		std::string client; // Empty when the node wants no pinhole.
		unsigned short port;
		unsigned int lease;
		// With an empty client: forget the pinhole without DeletePinhole, because PCP took
		// over and may share the gateway's entry.
		bool release = false;
	};
	// By protocol. A protocol without a target keeps its pinholes from AddIPv6Pinhole().
	std::map<int, SIPv6PinholeTarget> m_IPv6PinholeTargets;
	CUPnPMutex m_IPv6PinholeTargetMutex;
	CUPnPMutex m_RootDeviceListMutex;
	bool m_IGWDeviceDetected;
	mutable CUPnPMutex m_ServiceMapMutex;
	std::atomic<bool> m_gatewayMapped;
	std::atomic<int> m_registering;
	std::atomic<unsigned int> m_tcpPortMappings{ 0 };
	std::atomic<unsigned int> m_IPv6PinholeOpenings{ 0 };
	std::atomic<bool> m_IPv6TCPPinholeHeld{ false };
	std::atomic<bool> m_IPv6UDPPinholeHeld{ false };
	std::atomic<unsigned int> m_IPv6PinholeLosses{ 0 };
	std::atomic<bool> m_renewIPv6PinholesNow{ false };
	// When the last port sharing change arrived; 0 when none is pending.
	std::atomic<std::uint64_t> m_gatewayEventMs{ 0 };
	// The last value of each port sharing variable, by subscription ID and name. A new subscription
	// starts empty, so its first event counts as a change: a rebooted gateway lost our pinhole.
	std::map<std::string, std::map<std::string, std::string>> m_gatewayEventValues;
	CUPnPMutex m_gatewayEventValuesMutex;
	void ForgetGatewayEventValues(const std::string &sid);
	std::chrono::steady_clock::time_point m_searchDeadline;

public:
	CUPnPControlPoint(unsigned short udpPort);
	~CUPnPControlPoint();
	void Subscribe(CUPnPService &service);
	void Unsubscribe(CUPnPService &service);
	bool AddPortMappings(const std::vector<CUPnPPortMapping> &upnpPortMapping);
	// Try source-bound IPv6 control URLs first, then IPv4 firewall services for gateways that refuse
	// the IPv6 action. Stops at the first accepting firewall because only one UniqueID is retained.
	bool ExecuteOnIPv6FirewallService(const std::string &actionName,
		const std::vector<CUPnPArgumentValue> &argval,
		const std::string &sourceAddress,
		const char *resultArg,
		std::string *result);
	// One helper per SOAP action, so every argument list is built in exactly one place.
	bool SendAddPinhole(SIPv6Pinhole &pinhole);
	bool SendUpdatePinhole(SIPv6Pinhole &pinhole);
	void SendDeletePinhole(const SIPv6Pinhole &pinhole);

	//! Whether a gateway exposes IGD2 WANIPv6FirewallControl, which is what an inbound IPv6
	//! pinhole needs; a gateway that only maps IPv4 ports cannot open one.
	bool IPv6FirewallDetected() const;
	//! How many times a gateway accepted a TCP port mapping, the External Connections one too. A mapping
	//! sent again counts too: a router restart may have dropped it. Read by the main thread.
	unsigned int TCPPortMappings() const { return m_tcpPortMappings.load(); }
	//! How many AddPinhole requests a gateway granted for the TCP pinhole. A re-add after a failed
	//! renewal counts too: a router restart may have closed it. Read by the main thread.
	unsigned int IPv6PinholeOpenings() const { return m_IPv6PinholeOpenings.load(); }
	//! Whether a gateway holds our pinhole for this protocol, as of the last SOAP exchange.
	bool HoldsIPv6Pinhole(PinholeProtocol protocol) const
	{
		return protocol == PinholeProtocol::UDP ? m_IPv6UDPPinholeHeld.load()
							: m_IPv6TCPPinholeHeld.load();
	}
	//! How many times the gateway refused both a renewal and a new request for a held TCP pinhole.
	//! Read by the main thread.
	unsigned int IPv6PinholeLosses() const { return m_IPv6PinholeLosses.load(); }
	//! The next RenewExpiringIPv6Pinholes() renews every pinhole and retries refused ones now.
	void RenewIPv6PinholesNow() { m_renewIPv6PinholesNow = true; }
	//! True once after a burst of gateway events has settled. The gateway sends no event for a
	//! closed pinhole, but turning port sharing off or on changes its port mappings.
	bool TakeSettledGatewayChange();
	//! Hand a protocol's pinhole to PCP: the next pass forgets it without DeletePinhole.
	void ReleaseIPv6Pinhole(PinholeProtocol protocol);
	//! Record an inbound pinhole request and immediately try to send it. Recording comes first:
	//! discovery is asynchronous, so a request made before the gateway's firewall service registers
	//! is replayed by the registration path rather than lost.
	void AddIPv6Pinhole(const std::string &internalClient,
		unsigned short internalPort,
		int protocol,
		unsigned int leaseSeconds);
	//! Set the pinhole the node wants for this protocol: its address and port, or an empty address
	//! for none. The next RenewExpiringIPv6Pinholes() opens, moves or drops pinholes to match.
	void SetIPv6PinholeTarget(PinholeProtocol protocol,
		const std::string &client,
		unsigned short port,
		unsigned int leaseSeconds);
	//! Match the pinholes to the targets, then renew or re-add every recorded pinhole whose lease is
	//! close to expiry, and replace any that no longer names the current client address. Called off
	//! the main thread: a slow gateway must not stall it.
	void RenewExpiringIPv6Pinholes(const std::string &currentClient);
	//! Delete every pinhole this control point opened, and clear the targets so that no later pass
	//! opens them again.
	void DeleteIPv6Pinholes();
	//! The key a pinhole is stored under: protocol and port, since that is what it names.
	static std::string PinholeKey(int protocol, unsigned short port);
	bool DeletePortMappings(const std::vector<CUPnPPortMapping> &upnpPortMapping);

	UpnpClient_Handle GetUPnPClientHandle() const { return m_UPnPClientHandle; }

	bool GetIGWDeviceDetected() const { return m_IGWDeviceDetected; }
	void SetIGWDeviceDetected(bool b) { m_IGWDeviceDetected = b; }
	bool WanServiceDetected() const
	{
		CUPnPMutexLocker lock(m_ServiceMapMutex);
		return HasWANMappingService();
	}
	// True until a gateway has its mappings or the search has ended, or a little longer for a
	// gateway still registering. Work that needs the ports reachable, such as a server login, should
	// wait for this.
	bool DiscoveryPending() const;
	// Drops a service being deleted.
	void ForgetService(const CUPnPService *service);

	// Callback function
	static int Callback(
#if UPNP_VERSION >= 11800
		Upnp_EventType_e EventType, void *Event, void *Cookie);
#elif UPNP_VERSION >= 11430
		Upnp_EventType_e EventType, const void *Event, void *Cookie);
#elif UPNP_VERSION >= 11426
		Upnp_EventType_e EventType, void *Event, void *Cookie);
#elif UPNP_VERSION >= 10800
		Upnp_EventType_e EventType, const void *Event, void *Cookie);
#else
		Upnp_EventType EventType, void *Event, void *Cookie);
#endif

private:
	void OnEventReceived(const std::string &Sid, int EventKey, IXML_Document *ChangedVariables);
	void AddRootDevice(
		IXML_Element *rootDevice, const std::string &urlBase, const char *location, int expires);
	void RemoveRootDevice(const char *udn);
	void RefreshPortMappings();
	// The caller must hold m_ServiceMapMutex.
	bool HasWANMappingService() const;
	// The caller must hold m_ServiceMapMutex.
	void ApplyIPv6PinholeTarget(int protocol, const SIPv6PinholeTarget &target);
	// Guarded by m_ServiceMapMutex.
	void NoteIPv6PinholesHeld();
	bool ExecuteOnAnyService(
		const std::string &actionName, const std::vector<CUPnPArgumentValue> &argval);
	bool PrivateAddPortMapping(const CUPnPPortMapping &upnpPortMapping);
	bool PrivateDeletePortMapping(const CUPnPPortMapping &upnpPortMapping);

	// Suppress repeated UpnpDownloadXmlDoc() against URLs that just failed. SSDP ALIVE
	// announcements arrive in dense bursts, one per service class, every few seconds per
	// device. When the announcing device's HTTP server is unreachable each fetch pins a libupnp
	// worker thread for the full TCP-connect timeout; a single misbehaving device on a busy LAN
	// can saturate libupnp's internal pool. Each failed location URL is suppressed for
	// FAILED_FETCH_TTL_SECS before the next attempt.
	bool ShouldSkipAdvertisementFetch(const std::string &location);
	void RecordAdvertisementFetchResult(const std::string &location, bool success);
	std::map<std::string, time_t> m_failedFetchCache;
	CUPnPMutex m_failedFetchCacheMutex;
	static const int FAILED_FETCH_TTL_SECS = 300;
};

#endif /* AMULE_UPNP_H */

// File_checked_for_headers

/* SPDX-License-Identifier: GPL-2.0-only */
#include "payload.h"
#include "../include/DualShock3Hid.h"

enum {
	ControlPsm = 0x11,
	InterruptPsm = 0x13,
	PeerConfigured = 1,
	LocalConfigured = 2,
	Configured = PeerConfigured | LocalConfigured,
	PendingDisconnect = 4,
	Headroom = 16,
	WpadNoController = -1,
	WpadChannels = 4,
};

typedef struct {
	uint16_t result;
	uint8_t mtuPresent;
	uint8_t pad;
	uint16_t mtu;
	uint8_t qos[0x1a];
	uint8_t flushPresent;
	uint8_t options[0x17];
	uint16_t flags;
	uint16_t trailingPadding;
} Config;

typedef struct {
	uint16_t event, length, offset, layer;
} Buffer;

typedef void (*ConnectInd)(uint8_t*, uint16_t, uint16_t, uint8_t);

typedef struct {
	ConnectInd connectInd;
	void (*connectCfm)(uint16_t, uint16_t);
	void (*connectPending)(uint16_t);
	void (*configInd)(uint16_t, Config*);
	void (*configCfm)(uint16_t, Config*);
	void (*disconnectInd)(uint16_t, uint8_t);
	void (*disconnectCfm)(uint16_t, uint16_t);
	void (*qosViolation)(uint8_t*);
	void (*dataInd)(uint16_t, Buffer*);
	void (*congestion)(uint16_t, uint8_t);
} Callbacks;

typedef struct {
	uint32_t hold, trigger, release;
	uint8_t acceleration[0x14];
	float x, y, dx, dy, speed, horizonX, horizonY;
	uint8_t motion[0x20];
	uint8_t device;
	int8_t error, dpdValid;
	uint8_t format;
	uint8_t extension[0x24];
} KpadStatus;

_Static_assert(sizeof(Config) == 0x3c && offsetof(Config, flushPresent) == 0x20 && offsetof(Config, flags) == 0x38, "L2CAP configuration ABI");
_Static_assert(sizeof(KpadStatus) == 0x84 && offsetof(KpadStatus, device) == 0x5c, "KPAD ABI");

extern const uint8_t MenuDs3Address[6];
extern uint8_t MenuRegister(uint16_t, const Callbacks*);
extern void MenuHidConnectInd(uint8_t*, uint16_t, uint16_t, uint8_t);
extern uint8_t MenuConnectRsp(uint8_t*, uint8_t, uint16_t, uint16_t, uint16_t);
extern uint8_t MenuConfigReq(uint16_t, Config*);
extern uint8_t MenuConfigRsp(uint16_t, Config*);
extern uint8_t MenuDisconnectReq(uint16_t);
extern uint8_t MenuDisconnectRsp(uint16_t);
extern uint8_t MenuDataWrite(uint16_t, Buffer*);
extern Buffer* MenuGetBuffer(uint16_t);
extern void MenuFreeBuffer(Buffer*);
extern uint32_t MenuDisableInterrupts(void);
extern void MenuRestoreInterrupts(uint32_t);
extern uint64_t MenuGetTime(void);
extern int32_t MenuKpadRead(int32_t, KpadStatus*, uint32_t);
extern int32_t MenuWpadProbe(int32_t, uint32_t*);

typedef struct {
	uint16_t cid;
	uint8_t state;
	uint8_t congested;
} Channel;

static Channel control;
static Channel interrupt;
static Callbacks original;
static uint8_t playerLightSet;
static uint8_t reportAttempted, lightAttempted;
static uint64_t reportAttemptTime, lightAttemptTime;
static uint64_t connectionStart;
static volatile uint8_t hasReport;
static volatile uint32_t buttons;
static volatile uint32_t pressedSinceRead, releasedSinceRead;
static volatile int stickX, stickY;
/* Accessed on the Wii Menu controller thread. */
static int32_t assignedChannel = -1;
static uint32_t previousButtons;
static float cursorX, cursorY;

static Channel* FindChannel(uint16_t cid)
{
	if (cid && cid == control.cid)
		return &control;
	if (cid && cid == interrupt.cid)
		return &interrupt;
	return NULL;
}

static int MatchesAddress(const uint8_t* address)
{
	for (unsigned i = 0; i < 6; ++i)
		if (address[i] != MenuDs3Address[i])
			return 0;
	return 1;
}

extern void MenuConnectionRequest(uint8_t*, uint8_t*);
extern void MenuLinkConnectionRequest(uint8_t*);
extern uint8_t MenuConnectingAddress[6], MenuConnectingClass[3];
typedef void (*SecurityCallback)(uint8_t*, void*, uint8_t);
extern uint8_t MenuSecurityAccess(uint8_t*, uint16_t, uint16_t, uint8_t, SecurityCallback);

void ConnectionRequestHook(uint8_t* address, uint8_t* deviceClass)
{
	if (!MatchesAddress(address)) {
		MenuConnectionRequest(address, deviceClass);
		return;
	}
	/* USB pairing writes the Wii address to the DS3. It does not create a
	   Wii Remote link key or a WUD device entry. Accept this saved peer. */
	for (unsigned i = 0; i < 6; ++i)
		MenuConnectingAddress[i] = address[i];
	for (unsigned i = 0; i < 3; ++i)
		MenuConnectingClass[i] = deviceClass[i];
	MenuLinkConnectionRequest(address);
}

uint8_t SecurityAccessHook(uint8_t* address, uint16_t psm, uint16_t handle,
		uint8_t outgoing, SecurityCallback callback)
{
	if (!MatchesAddress(address) || (psm != ControlPsm && psm != InterruptPsm))
		return MenuSecurityAccess(address, psm, handle, outgoing, callback);
	/* The paired DS3 uses HID without Wii Remote authentication. */
	if (callback)
		callback(address, NULL, 0);
	return 0;
}

static uint8_t SendControlReport(const uint8_t* report, uint16_t length)
{
	if (control.state != Configured || control.congested)
		return 0;
	Buffer* buffer = MenuGetBuffer(sizeof(*buffer) + Headroom + length);
	if (!buffer)
		return 0;
	buffer->event = 0;
	buffer->length = length;
	buffer->offset = Headroom;
	buffer->layer = 0;
	uint8_t* data = (uint8_t*)(buffer + 1) + Headroom;
	for (unsigned i = 0; i < length; ++i)
		data[i] = report[i];
	/* L2CA_DataWrite consumes the buffer even on failure. */
	return MenuDataWrite(control.cid, buffer) != 0;
}

static void EnableReports(void)
{
	if (hasReport || control.state != Configured || interrupt.state != Configured || control.congested)
		return;
	const uint64_t now = MenuGetTime();
	/* The Wii timebase runs at 60.75 MHz. Retry at most twice per second. */
	if (!reportAttempted || now - reportAttemptTime >= 30375000) {
		reportAttempted = 1;
		reportAttemptTime = now;
		SendControlReport(DualShock3EnableReport, sizeof(DualShock3EnableReport));
	}
}

static void SetPlayerLight(void)
{
	if (!hasReport || playerLightSet || control.state != Configured || control.congested)
		return;
	const uint64_t now = MenuGetTime();
	if (!lightAttempted || now - lightAttemptTime >= 30375000) {
		lightAttempted = 1;
		lightAttemptTime = now;
		playerLightSet = SendControlReport(DualShock3PlayerLightReport, sizeof(DualShock3PlayerLightReport));
	}
}

static void StopChannel(Channel* channel)
{
	if (!channel->cid || channel->state == PendingDisconnect)
		return;
	channel->state = PendingDisconnect;
	if (!MenuDisconnectReq(channel->cid))
		*channel = (Channel){0};
}

static void StopInput(void)
{
	playerLightSet = 0;
	reportAttempted = lightAttempted = 0;
	const uint32_t level = MenuDisableInterrupts();
	hasReport = 0;
	buttons = 0;
	pressedSinceRead = releasedSinceRead = 0;
	stickX = stickY = 0;
	MenuRestoreInterrupts(level);
	StopChannel(&control);
	StopChannel(&interrupt);
}

extern void MenuWudSecurity(uint8_t, void*);

void WudSecurityHook(uint8_t event, void* data)
{
	/* BTA events 2..6 begin with the peer address. WUD only owns Wii Remotes. */
	if (event >= 2 && event <= 6 && data && MatchesAddress(data)) {
		if (event == 6) {
			control = (Channel){0};
			interrupt = (Channel){0};
			StopInput();
		}
		return;
	}
	MenuWudSecurity(event, data);
}

static void Connect(uint8_t* address, uint16_t cid, uint16_t psm, uint8_t id)
{
	if (!MatchesAddress(address) || (psm != ControlPsm && psm != InterruptPsm)) {
		original.connectInd(address, cid, psm, id);
		return;
	}

	Channel* channel = psm == ControlPsm ? &control : &interrupt;
	if (channel->cid || control.state == PendingDisconnect || interrupt.state == PendingDisconnect) {
		MenuConnectRsp(address, id, cid, 4, 0);
		return;
	}

	if (!control.cid && !interrupt.cid)
		connectionStart = MenuGetTime();
	*channel = (Channel){.cid = cid};
	Config config = {0};
	config.mtuPresent = 1;
	config.mtu = 128;
	if (!MenuConnectRsp(address, id, cid, 0, 0) || !MenuConfigReq(cid, &config))
		StopInput();
}

static void ConfigInd(uint16_t cid, Config* config)
{
	Channel* channel = FindChannel(cid);
	if (!channel) {
		original.configInd(cid, config);
		return;
	}
	if (channel->state == PendingDisconnect)
		return;
	config->mtuPresent = 0;
	config->flushPresent = 0;
	config->result = 0;
	if (!MenuConfigRsp(cid, config)) {
		StopInput();
		return;
	}
	if (!(config->flags & 1))
		channel->state |= PeerConfigured;
	EnableReports();
}

static void ConfigCfm(uint16_t cid, Config* config)
{
	Channel* channel = FindChannel(cid);
	if (!channel) {
		original.configCfm(cid, config);
		return;
	}
	if (channel->state == PendingDisconnect)
		return;
	if (config->result) {
		StopInput();
		return;
	}
	if (!(config->flags & 1))
		channel->state |= LocalConfigured;
	EnableReports();
}

static void DisconnectInd(uint16_t cid, uint8_t acknowledge)
{
	Channel* channel = FindChannel(cid);
	if (!channel) {
		original.disconnectInd(cid, acknowledge);
		return;
	}
	if (acknowledge)
		MenuDisconnectRsp(cid);
	*channel = (Channel){0};
	StopInput();
}

static void DisconnectCfm(uint16_t cid, uint16_t result)
{
	Channel* channel = FindChannel(cid);
	if (!channel) {
		original.disconnectCfm(cid, result);
		return;
	}
	*channel = (Channel){0};
	StopInput();
}

static void DataInd(uint16_t cid, Buffer* buffer)
{
	Channel* channel = FindChannel(cid);
	if (!channel) {
		original.dataInd(cid, buffer);
		return;
	}

	const uint8_t* data = (const uint8_t*)(buffer + 1) + buffer->offset;
	if (channel == &interrupt && channel->state == Configured &&
	    control.state == Configured && buffer->length == 50 &&
	    data[0] == 0xa1 && data[1] == 0x01 && data[2] != 0xff) {
		uint32_t hold = (data[3] & 0x01) ? 0x1000 : 0; /* Select to Minus */
		if (data[3] & 0x08) hold |= 0x0010; /* Start to Plus */
		if (data[3] & 0x10) hold |= 0x0008;
		if (data[3] & 0x20) hold |= 0x0002;
		if (data[3] & 0x40) hold |= 0x0004;
		if (data[3] & 0x80) hold |= 0x0001;
		if (data[4] & 0x80) hold |= 0x0200; /* Square to 1 */
		if (data[4] & 0x10) hold |= 0x0100; /* Triangle to 2 */
		if (data[4] & 0x20) hold |= 0x0400; /* Circle to B */
		if (data[4] & 0x40) hold |= 0x0800; /* Cross to A */
		if (data[5] & 1) hold |= 0x8000; /* PS to Home */
		const uint32_t level = MenuDisableInterrupts();
		pressedSinceRead |= hold & ~buttons;
		releasedSinceRead |= buttons & ~hold;
		buttons = hold;
		stickX = data[7] - 128;
		stickY = data[8] - 128;
		hasReport = 1;
		MenuRestoreInterrupts(level);
	}
	MenuFreeBuffer(buffer);
	if (channel == &interrupt)
		SetPlayerLight();
}

static void Congestion(uint16_t cid, uint8_t congested)
{
	Channel* channel = FindChannel(cid);
	if (!channel) {
		if (original.congestion)
			original.congestion(cid, congested);
	} else {
		channel->congested = congested;
		if (!congested) {
			EnableReports();
			SetPlayerLight();
		}
	}
}

uint8_t RegisterHook(uint16_t psm, const Callbacks* callbacks)
{
	if ((psm != ControlPsm && psm != InterruptPsm) || callbacks->connectInd != MenuHidConnectInd)
		return MenuRegister(psm, callbacks);
	/* The SDK registers the same HID table on both PSMs. It copies the table. */
	original = *callbacks;
	Callbacks wrapped = *callbacks;
	wrapped.connectInd = Connect;
	wrapped.configInd = ConfigInd;
	wrapped.configCfm = ConfigCfm;
	wrapped.disconnectInd = DisconnectInd;
	wrapped.disconnectCfm = DisconnectCfm;
	wrapped.dataInd = DataInd;
	wrapped.congestion = Congestion;
	return MenuRegister(psm, &wrapped);
}

static float Move(float position, int axis)
{
	if (axis > 18)
		position += (axis - 18) * (0.05f / 110.0f);
	else if (axis < -18)
		position += (axis + 18) * (0.05f / 110.0f);
	if (position > 0.98f)
		return 0.98f;
	if (position < -0.98f)
		return -0.98f;
	return position;
}

int32_t ControllerProbeHook(int32_t channel, uint32_t* type)
{
	if (channel == 0) {
		const uint32_t level = MenuDisableInterrupts();
		if (!hasReport && (control.cid || interrupt.cid) &&
		    control.state != PendingDisconnect && interrupt.state != PendingDisconnect &&
		    MenuGetTime() - connectionStart >= 486000000) {
			StopInput();
		} else {
			EnableReports();
			SetPlayerLight();
		}
		MenuRestoreInterrupts(level);
	}
	const int32_t result = MenuWpadProbe(channel, type);
	if (channel < 0 || channel >= WpadChannels)
		return result;
	if (result != WpadNoController) {
		if (channel == assignedChannel) {
			assignedChannel = -1;
			previousButtons = 0;
		}
		return result;
	}

	/* The menu probes a slot before reading KPAD. Advertise only to that
	   caller so the SDK's internal hardware probe still sees the real slot. */
	if (hasReport && assignedChannel < 0)
		assignedChannel = channel;
	if (channel != assignedChannel)
		return result;
	if (!hasReport && !previousButtons) {
		assignedChannel = -1;
		return result;
	}
	if (type)
		*type = 0; /* Wii Remote without an extension. */
	return 0;
}

int32_t ReadHook(int32_t channel, KpadStatus* status, uint32_t length)
{
	const int32_t count = MenuKpadRead(channel, status, length);
	if (assignedChannel < 0 || channel != assignedChannel || !status || !length)
		return count;
	if (MenuWpadProbe(channel, NULL) != WpadNoController) {
		assignedChannel = -1;
		previousButtons = 0;
		return count;
	}

	const uint32_t level = MenuDisableInterrupts();
	const uint8_t active = hasReport;
	const uint32_t hold = buttons;
	const uint32_t pressed = pressedSinceRead;
	const uint32_t released = releasedSinceRead;
	pressedSinceRead = releasedSinceRead = 0;
	const int x = stickX;
	const int y = stickY;
	MenuRestoreInterrupts(level);
	if (!active && !previousButtons) {
		assignedChannel = -1;
		return count;
	}

	uint8_t* bytes = (uint8_t*)status;
	for (unsigned i = 0; i < sizeof(*status); ++i)
		bytes[i] = 0;
	status->hold = hold;
	status->trigger = pressed | (hold & ~previousButtons);
	status->release = released | (previousButtons & ~hold);
	previousButtons = hold;
	if (!active)
		assignedChannel = -1;
	if (active) {
		const float nextX = Move(cursorX, x);
		const float nextY = Move(cursorY, y);
		status->dx = nextX - cursorX;
		status->dy = nextY - cursorY;
		cursorX = nextX;
		cursorY = nextY;
		status->dpdValid = 1;
	}
	status->x = cursorX;
	status->y = cursorY;
	status->horizonX = 1.0f;
	status->format = 2;
	return 1;
}

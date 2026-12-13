/* The SimpleLink Wi-Fi host driver's porting header, for the IC-705's
 * Wi-Fi module (a TI SimpleLink CC3120-class network processor, the NWP,
 * on RSPI1). It stands in for TI's own porting/user.h, which is for the
 * CC3220 and TI-RTOS: simplelink.h includes it by this path.
 *
 * The driver runs "non-OS": one task, wifi.c's, makes every sl_ call, and
 * nothing else touches the NWP. So a lock never has to wait, and a sync
 * object is a count that the waiting loop (nwp_sync_wait, nwp.c) polls
 * while it feeds the driver: the NWP's IRQ line is polled there too, and
 * the driver's queued "spawn" work runs there. The interface is nwp.c's.
 *
 * Nothing here writes the NWP's own flash: wifi.c makes no persistent
 * setting (see there). */
#ifndef __USER_H__
#define __USER_H__

#include <stdint.h>
#include <string.h>

typedef int Fd_t;
/* the driver's receive handler, _SlDrvRxIrqHandler(void *) */
typedef void (*SL_P_EVENT_HANDLER)(void *pValue);
#define P_EVENT_HANDLER SL_P_EVENT_HANDLER

/* nwp.c: the module's pins, RSPI1 and the driver's waiting */
Fd_t nwp_if_open(char *name, unsigned long flags);
int nwp_if_close(Fd_t fd);
int nwp_if_read(Fd_t fd, unsigned char *buf, int len);
int nwp_if_write(Fd_t fd, unsigned char *buf, int len);
int nwp_irq_register(P_EVENT_HANDLER handler, void *value);
void nwp_irq_mask(void);
void nwp_irq_unmask(void);
void nwp_enable(void);                  /* nHIB high: the NWP starts */
void nwp_disable(void);                 /* nHIB low: it hibernates */
int nwp_sync_wait(volatile uint32_t *obj, uint32_t ms);
uint32_t nwp_ms(void);

#define SL_TIMESTAMP_MAX_VALUE          0xFFFFFFFFu
#define SL_TIMESTAMP_TICKS_IN_10_MILLISECONDS 10u   /* nwp_ms() counts ms */
#define slcb_GetTimestamp               nwp_ms

/* static memory: no allocator here */
#define MAX_CONCURRENT_ACTIONS          5
#define SL_MAX_ASYNC_BUFFERS            MAX_CONCURRENT_ACTIONS

/* what is built in: the station, DHCP, sockets for later; no HTTP server */
#define SL_INC_ARG_CHECK
#define SL_INC_EXT_API
#define SL_INC_WLAN_PKG
#define SL_INC_SOCKET_PKG
#define SL_INC_NET_APP_PKG
#define SL_INC_NET_CFG_PKG
#define SL_INC_NVMEM_PKG
#define SL_INC_SOCK_CLIENT_SIDE_API
#define SL_INC_SOCK_SERVER_SIDE_API
#define SL_INC_SOCK_RECV_API
#define SL_INC_SOCK_SEND_API

#define sl_DeviceEnablePreamble()
#define sl_DeviceEnable()               nwp_enable()
#define sl_DeviceDisable()              nwp_disable()

#define _SlFd_t                         Fd_t
#define sl_IfOpen                       nwp_if_open
#define sl_IfClose                      nwp_if_close
#define sl_IfRead                       nwp_if_read
#define sl_IfWrite                      nwp_if_write
#define sl_IfRegIntHdlr(h, v)           nwp_irq_register(h, v)
#define sl_IfMaskIntHdlr()              nwp_irq_mask()
#define sl_IfUnMaskIntHdlr()            nwp_irq_unmask()
#define sl_IfStartWriteSequence
#define sl_IfEndWriteSequence

/* the OS adaptation, non-OS: SL_PLATFORM_MULTI_THREADED is not defined
 * (source/nonos.h gives SL_OS_WAIT_FOREVER, SL_OS_NO_WAIT and the rest).
 * sl_Stop's wait for the shutdown is the CC3220's: nothing on the CC3120. */
#define WAIT_NWP_SHUTDOWN_READY

typedef volatile uint32_t _SlSyncObj_t;
#define sl_SyncObjCreate(p, name)       (*(p) = 0, 0)
#define sl_SyncObjDelete(p)             (*(p) = 0, 0)
#define sl_SyncObjSignal(p)             ((*(p))++, 0)
#define sl_SyncObjSignalFromIRQ(p)      ((*(p))++, 0)
#define sl_SyncObjWait(p, ms)           nwp_sync_wait((p), (ms))
#define sl_SyncObjGetCount(p, v)        (*(v) = *(p))
#define sl_SyncObjClear(p)              (*(p) = 0, 0)

/* one task: a lock is always free */
typedef volatile uint32_t _SlLockObj_t;
#define sl_LockObjCreate(p, name)       (*(p) = 0, 0)
#define sl_LockObjDelete(p)             (0)
#define sl_LockObjLock(p, ms)           (0)
#define sl_LockObjUnlock(p)             (0)

/* the events, to wifi.c */
#define slcb_WlanEvtHdlr                wifi_wlan_event
#define slcb_NetAppEvtHdlr              wifi_netapp_event
#define slcb_DeviceGeneralEvtHdlr       wifi_device_event
#define slcb_SockEvtHdlr                wifi_sock_event
#define slcb_DeviceFatalErrorEvtHdlr    wifi_fatal_event

#endif

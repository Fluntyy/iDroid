// SPDX-License-Identifier: GPL-3.0-or-later

// Publishes live Android cellular (SIM presence, operator name, signal bars, LTE/4G/5G radio type)
// and Wi-Fi indicator state from ikernel (net.idroid.status) into iOS SystemStatus domains so the
// iOS status bar and Control Center show real host carrier and connectivity indicators.
#import <Foundation/Foundation.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <time.h>

@interface NSObject (IDroidSystemStatus)
+ (id)emptyChangeContext;
- (id)data;
- (id)volatileData;
- (void)setData:(id)data;
- (void)setVolatileData:(id)data;
- (void)updateDataWithBlock:(void (^)(id data))block;
- (void)updateVolatileDataWithBlock:(void (^)(id data))block;
- (void)_setData:(id)data withChangeContext:(id)context completion:(id)completion;
- (void)_setVolatileData:(id)data withChangeContext:(id)context completion:(id)completion;
- (void)observeDataWithBlock:(void (^)(id data))block;
- (id)SIMOneInfo;
- (void)setSIMOneInfo:(id)info;
- (void)setSIMTwoInfo:(id)info;
- (void)setDualSIMEnabled:(BOOL)enabled;
- (void)setUsingStewieConnectionOverInternet:(BOOL)stewie;
- (void)setBootstrap:(BOOL)bootstrap;
- (void)setLabel:(NSString *)label;
- (void)setShortLabel:(NSString *)shortLabel;
- (void)setCallForwardingEnabled:(BOOL)enabled;
- (void)setCellularRadioCapabilityEnabled:(BOOL)enabled;
- (void)setRadioModuleDead:(BOOL)dead;
- (void)setUsingStewieForSOS:(BOOL)stewie;
- (void)setInactiveSOSEnabled:(BOOL)sos;
- (void)setUsingStewieConnection:(BOOL)stewie;
- (void)setSIMPresent:(BOOL)present;
- (void)setServiceState:(NSUInteger)state;
- (void)setCellularServiceState:(NSUInteger)state;
- (void)setServiceDescription:(NSString *)desc;
- (void)setSecondaryServiceDescription:(NSString *)desc;
- (void)setSignalStrengthBars:(NSUInteger)bars;
- (void)setMaxSignalStrengthBars:(NSUInteger)maxBars;
- (void)setDataNetworkType:(NSUInteger)type;
- (void)setWifiActive:(BOOL)active;
- (void)setDataActive:(BOOL)active;
- (void)setProvidingDataConnection:(BOOL)providing;
- (void)setPreferredForDataConnections:(BOOL)preferred;
- (void)setRegisteredWithoutCellular:(BOOL)withoutCell;
- (NSString *)serviceDescription;
- (NSUInteger)serviceState;
- (NSUInteger)signalStrengthBars;
- (NSUInteger)dataNetworkType;
@end

struct GuestStatus {
  int valid;
  int sim;
  int cell;
  int bars;
  int net;
  int wifi;
  int wbars;
  char carrier[64];
};

static struct GuestStatus read_kernel_status(void) {
  struct GuestStatus st;
  memset(&st, 0, sizeof(st));
  char buf[256];
  size_t len = sizeof(buf) - 1;
  if (sysctlbyname("net.idroid.status", buf, &len, NULL, 0) != 0 || len == 0) {
    return st;
  }
  buf[len < sizeof(buf) ? len : sizeof(buf) - 1] = '\0';
  int valid = 0, sim = 0, cell = 0, bars = 0, net = 0, wifi = 0, wbars = 0;
  char op[64] = {0};
  const char *op_ptr = strstr(buf, "op=");
  if (sscanf(buf, "valid=%d sim=%d cell=%d bars=%d net=%d wifi=%d wbars=%d",
             &valid, &sim, &cell, &bars, &net, &wifi, &wbars) >= 7) {
    st.valid = valid;
    st.sim = sim;
    st.cell = cell;
    st.bars = bars;
    st.net = net;
    st.wifi = wifi;
    st.wbars = wbars;
    if (op_ptr) {
      snprintf(op, sizeof(op), "%s", op_ptr + 3);
      size_t n = strlen(op);
      while (n > 0 && (op[n - 1] == '\n' || op[n - 1] == '\r')) op[--n] = '\0';
      snprintf(st.carrier, sizeof(st.carrier), "%s", op);
    }
  }
  return st;
}

static NSUInteger map_ios_data_network_type(int net) {
  // STTelephonyDataNetworkType values from SBStatusBarStateAggregator _updateDataNetworkItem:
  // 0=None, 1=1x, 2=GPRS, 3=EDGE, 4/5=3G, 6=4G, 7=LTE, 8=LTE-A, 9=LTE+, 10=5GE, 11=5G, 12=5G+
  switch (net) {
    case 1: return 2;   // GPRS
    case 2: return 3;   // EDGE
    case 3: return 4;   // 3G
    case 4: return 6;   // 4G
    case 5: return 7;   // LTE
    case 6: return 11;  // 5G
    case 7: return 12;  // 5G+
    default: return 0;
  }
}

static uint64_t mono_ms(void) {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
  return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static void write_status_log(const char *line) {
  FILE *fp = fopen("/tmp/idroid-statusd.log", "w");
  if (fp) {
    fputs(line, fp);
    fputc('\n', fp);
    fclose(fp);
  }
}

static void apply_tel_data(id data, Class simInfoCls, NSString *carrier, NSUInteger bars,
                           BOOL simPresent, NSUInteger svcState, NSUInteger iosNet,
                           BOOL dataActive) {
  if (!data) return;
  if ([data respondsToSelector:@selector(setCellularRadioCapabilityEnabled:)]) {
    [data setCellularRadioCapabilityEnabled:YES];
  }
  if ([data respondsToSelector:@selector(setRadioModuleDead:)]) {
    [data setRadioModuleDead:NO];
  }
  if ([data respondsToSelector:@selector(setDualSIMEnabled:)]) {
    [data setDualSIMEnabled:NO];
  }
  if ([data respondsToSelector:@selector(setSIMTwoInfo:)]) {
    [data setSIMTwoInfo:nil];
  }
  if ([data respondsToSelector:@selector(setUsingStewieForSOS:)]) {
    [data setUsingStewieForSOS:NO];
  }
  if ([data respondsToSelector:@selector(setInactiveSOSEnabled:)]) {
    [data setInactiveSOSEnabled:NO];
  }
  if ([data respondsToSelector:@selector(setUsingStewieConnection:)]) {
    [data setUsingStewieConnection:NO];
  }
  if ([data respondsToSelector:@selector(setUsingStewieConnectionOverInternet:)]) {
    [data setUsingStewieConnectionOverInternet:NO];
  }
  // Allocate a fresh SIMInfo rather than mutableCopy so stale isBootstrap / Searching state
  // from SpringBoard's stock telephony domain cannot stick around and hide carrier/RAT items.
  id sim = simInfoCls ? [simInfoCls new] : nil;
  if (sim) {
    if ([sim respondsToSelector:@selector(setBootstrap:)])
      [sim setBootstrap:NO];
    if ([sim respondsToSelector:@selector(setCallForwardingEnabled:)])
      [sim setCallForwardingEnabled:NO];
    if ([sim respondsToSelector:@selector(setSIMPresent:)]) [sim setSIMPresent:simPresent];
    if ([sim respondsToSelector:@selector(setServiceState:)]) [sim setServiceState:svcState];
    if ([sim respondsToSelector:@selector(setCellularServiceState:)]) [sim setCellularServiceState:svcState];
    if ([sim respondsToSelector:@selector(setLabel:)])
      [sim setLabel:carrier];
    if ([sim respondsToSelector:@selector(setShortLabel:)])
      [sim setShortLabel:carrier];
    if ([sim respondsToSelector:@selector(setServiceDescription:)])
      [sim setServiceDescription:carrier];
    if ([sim respondsToSelector:@selector(setSecondaryServiceDescription:)])
      [sim setSecondaryServiceDescription:nil];
    if ([sim respondsToSelector:@selector(setMaxSignalStrengthBars:)])
      [sim setMaxSignalStrengthBars:4];
    if ([sim respondsToSelector:@selector(setSignalStrengthBars:)])
      [sim setSignalStrengthBars:bars];
    if ([sim respondsToSelector:@selector(setDataNetworkType:)])
      [sim setDataNetworkType:iosNet];
    if ([sim respondsToSelector:@selector(setDataActive:)])
      [sim setDataActive:dataActive];
    if ([sim respondsToSelector:@selector(setProvidingDataConnection:)])
      [sim setProvidingDataConnection:dataActive];
    if ([sim respondsToSelector:@selector(setPreferredForDataConnections:)])
      [sim setPreferredForDataConnections:(svcState == 2)];
    if ([sim respondsToSelector:@selector(setRegisteredWithoutCellular:)])
      [sim setRegisteredWithoutCellular:NO];
    if ([data respondsToSelector:@selector(setSIMOneInfo:)]) [data setSIMOneInfo:sim];
  }
}

static void publish_status(id telPub, Class telPubCls, Class telDataCls, id wifiPub,
                           Class simInfoCls, const struct GuestStatus *st, BOOL logIt) {
  if (!st->valid) return;
  NSString *carrier = st->carrier[0] ? [NSString stringWithUTF8String:st->carrier] : @"";
  NSUInteger bars = (NSUInteger)(st->bars < 0 ? 0 : (st->bars > 4 ? 4 : st->bars));
  NSUInteger wbars = (NSUInteger)(st->wbars < 0 ? 0 : (st->wbars > 3 ? 3 : st->wbars));
  BOOL simPresent = st->sim != 0 || carrier.length > 0;
  // STTelephonyServiceState: 0=NoService, 1=Searching, 2=Registered/InService, 3=Emergency/SOSOnly
  NSUInteger svcState = (simPresent && carrier.length > 0) ? 2 : 0;
  NSUInteger iosNet = map_ios_data_network_type(st->net);
  BOOL dataActive = (svcState == 2 && iosNet != 0 && st->wifi == 0);

  @try {
    if (telPub) {
      id freshData = telDataCls ? [telDataCls new] : nil;
      if (freshData) {
        apply_tel_data(freshData, simInfoCls, carrier, bars, simPresent, svcState, iosNet, dataActive);
      }
      void (^block)(id) = ^(id data) {
        apply_tel_data(data, simInfoCls, carrier, bars, simPresent, svcState, iosNet, dataActive);
      };
      // Publish to BOTH volatile data (which overlays persistent data in STStatusServer) and
      // persistent data so STTelephonyStatusDomainDataProvider cannot leave "Searching" behind.
      if (freshData && [telPub respondsToSelector:@selector(_setVolatileData:withChangeContext:completion:)]) {
        id ctx = [telPubCls respondsToSelector:@selector(emptyChangeContext)]
            ? [telPubCls emptyChangeContext] : nil;
        [telPub _setVolatileData:freshData withChangeContext:ctx completion:nil];
      } else if ([telPub respondsToSelector:@selector(setVolatileData:)] && freshData) {
        [telPub setVolatileData:freshData];
      } else if ([telPub respondsToSelector:@selector(updateVolatileDataWithBlock:)]) {
        [telPub updateVolatileDataWithBlock:block];
      }
      if (freshData && [telPub respondsToSelector:@selector(_setData:withChangeContext:completion:)]) {
        id ctx = [telPubCls respondsToSelector:@selector(emptyChangeContext)]
            ? [telPubCls emptyChangeContext] : nil;
        [telPub _setData:freshData withChangeContext:ctx completion:nil];
      } else if ([telPub respondsToSelector:@selector(setData:)] && freshData) {
        [telPub setData:freshData];
      } else if ([telPub respondsToSelector:@selector(updateDataWithBlock:)]) {
        [telPub updateDataWithBlock:block];
      }
    }

    if (wifiPub) {
      void (^block)(id) = ^(id data) {
        if ([data respondsToSelector:@selector(setWifiActive:)])
          [data setWifiActive:(st->wifi != 0)];
        if ([data respondsToSelector:@selector(setSignalStrengthBars:)])
          [data setSignalStrengthBars:wbars];
      };
      if ([wifiPub respondsToSelector:@selector(updateVolatileDataWithBlock:)]) {
        [wifiPub updateVolatileDataWithBlock:block];
      }
      if ([wifiPub respondsToSelector:@selector(updateDataWithBlock:)]) {
        [wifiPub updateDataWithBlock:block];
      }
    }
    if (logIt) {
      char msg[256];
      snprintf(msg, sizeof(msg),
               "idroid-statusd: published sim=%d svc=%lu op=%s bars=%lu net=%lu wifi=%d wbars=%lu",
               simPresent ? 1 : 0, (unsigned long)svcState, carrier.UTF8String,
               (unsigned long)bars, (unsigned long)iosNet, st->wifi, (unsigned long)wbars);
      fprintf(stderr, "%s\n", msg);
      fflush(stderr);
      write_status_log(msg);
    }
  } @catch (NSException *ex) {
    fprintf(stderr, "idroid-statusd: exception publishing SystemStatus: %s\n",
            ex.reason ? ex.reason.UTF8String : "unknown");
    fflush(stderr);
  }
}

int main(void) {
  void *fw = dlopen("/System/Library/PrivateFrameworks/SystemStatus.framework/SystemStatus", RTLD_LAZY);
  if (!fw) {
    fprintf(stderr, "idroid-statusd: dlopen SystemStatus failed: %s\n", dlerror() ?: "unknown");
  }
  Class telPubCls = NSClassFromString(@"STTelephonyStatusDomainPublisher");
  Class telDomCls = NSClassFromString(@"STTelephonyStatusDomain");
  Class telDataCls = NSClassFromString(@"STMutableTelephonyStatusDomainData");
  Class wifiPubCls = NSClassFromString(@"STWifiStatusDomainPublisher");
  Class simInfoCls = NSClassFromString(@"STMutableTelephonyStatusDomainSIMInfo");
  id telPub = telPubCls ? [[telPubCls alloc] init] : nil;
  id telDom = telDomCls ? [[telDomCls alloc] init] : nil;
  id wifiPub = wifiPubCls ? [[wifiPubCls alloc] init] : nil;
  fprintf(stderr, "idroid-statusd: init telPub=%p telDom=%p telData=%p wifiPub=%p simInfo=%p\n",
          (__bridge void *)telPub, (__bridge void *)telDom, (__bridge void *)telDataCls,
          (__bridge void *)wifiPub, (__bridge void *)simInfoCls);
  fflush(stderr);

  dispatch_queue_t q = dispatch_queue_create("dev.idroid.statusd", DISPATCH_QUEUE_SERIAL);
  __block struct GuestStatus last;
  __block int ticks = 0;
  __block uint64_t lastFixMs = 0;
  memset(&last, 0, sizeof(last));

  if (telDom && [telDom respondsToSelector:@selector(observeDataWithBlock:)]) {
    [telDom observeDataWithBlock:^(id domData) {
      dispatch_async(q, ^{
        @autoreleasepool {
          struct GuestStatus now = read_kernel_status();
          if (!now.valid) return;
          NSString *wantCarrier = now.carrier[0] ? [NSString stringWithUTF8String:now.carrier] : @"";
          BOOL wantSim = now.sim != 0 || wantCarrier.length > 0;
          NSUInteger wantSvc = (wantSim && wantCarrier.length > 0) ? 2 : 0;
          id sim = [domData respondsToSelector:@selector(SIMOneInfo)] ? [domData SIMOneInfo] : nil;
          NSString *gotCarrier = (sim && [sim respondsToSelector:@selector(serviceDescription)])
              ? ([sim serviceDescription] ?: @"") : @"";
          NSUInteger gotSvc = (sim && [sim respondsToSelector:@selector(serviceState)])
              ? [sim serviceState] : 0;
          if (![gotCarrier isEqualToString:wantCarrier] || gotSvc != wantSvc) {
            uint64_t t = mono_ms();
            if (t == 0 || t - lastFixMs >= 1000) {
              lastFixMs = t;
              publish_status(telPub, telPubCls, telDataCls, wifiPub, simInfoCls, &now, YES);
              last = now;
            }
          }
        }
      });
    }];
  }

  dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, q);
  dispatch_source_set_event_handler(timer, ^{
    @autoreleasepool {
      struct GuestStatus now = read_kernel_status();
      BOOL changed = memcmp(&now, &last, sizeof(now)) != 0;
      BOOL periodic = (++ticks % 2) == 0;  // re-publish every 4s in case SpringBoard started or overwrote it later
      if (now.valid && (changed || periodic)) {
        publish_status(telPub, telPubCls, telDataCls, wifiPub, simInfoCls, &now, changed);
        last = now;
      }
    }
  });
  dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC),
                            2 * NSEC_PER_SEC, NSEC_PER_SEC / 2);
  dispatch_resume(timer);
  dispatch_main();
  return 0;
}

#ifndef ZIRAN_HOST_INTERFACES_H
#define ZIRAN_HOST_INTERFACES_H

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#if !defined(__ANDROID__) || __ANDROID_API__ >= 24
#include <ifaddrs.h>
#include <netpacket/packet.h>

/* Pass copied fields only. Do not retain the host list in an image or expose
 * link statistics through ifa_data, which is unused in the Android ABI. */
static ZxValue interface_address(ZxRuntime *r, const struct sockaddr *address) {
  if (address) {
    switch (address->sa_family) {
    case AF_INET:
      return bytes_value(r, (const char *)address, sizeof(struct sockaddr_in));
    case AF_INET6:
      return bytes_value(r, (const char *)address, sizeof(struct sockaddr_in6));
    case AF_PACKET: {
      const struct sockaddr_ll *link = (const struct sockaddr_ll *)address;
      size_t length = link->sll_halen;
      if (length > sizeof link->sll_addr) {
        length = sizeof link->sll_addr;
      }
      return bytes_value(r, (const char *)link,
                         offsetof(struct sockaddr_ll, sll_addr) + length);
    }
    }
  }
  return text_value(r, "");
}

static ZxValue interface_list(ZxRuntime *r, int addresses) {
  ZxValue status = zx_number(0);
  ZxValue result = zx_array(r, &status, 1);
  if (!addresses) {
    struct if_nameindex *list = if_nameindex();
    if (!list) {
      return failure(r);
    }
    for (struct if_nameindex *p = list; p->if_index; p++) {
      ZxValue item[] = {zx_number(p->if_index), text_value(r, p->if_name)};
      zx_array_push(r, result, zx_array(r, item, 2));
    }
    if_freenameindex(list);
  } else {
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list)) {
      return failure(r);
    }
    for (const struct ifaddrs *p = list; p; p = p->ifa_next) {
      ZxValue item[] = {zx_number(p->ifa_flags), text_value(r, p->ifa_name),
                        interface_address(r, p->ifa_addr),
                        interface_address(r, p->ifa_netmask),
                        interface_address(r, p->ifa_dstaddr)};
      zx_array_push(r, result, zx_array(r, item, 5));
    }
    freeifaddrs(list);
  }
  return result;
}
#endif
#endif

static ZxValue host_interfaces(ZxRuntime *r, ZxValue self, const ZxValue *args,
                               size_t n) {
  (void)self;
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  double op = argument_number(args, n, 0, "host.interfaces");
  if (op == 4) {
    size_t length;
    char *name = argument_bytes(r, args, n, 1, &length, "host.interfaces");
    struct ifreq request = {0};
    if (!length || length >= sizeof request.ifr_name || memchr(name, 0, length)) {
      free(name);
      errno = ENODEV;
      return failure(r);
    }
    memcpy(request.ifr_name, name, length);
    free(name);
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
      return failure(r);
    }
    int result = ioctl(fd, SIOCGIFMTU, &request);
    int error = errno;
    close(fd);
    if (result < 0) {
      errno = error;
      return failure(r);
    }
    ZxValue out[] = {zx_number(0), zx_number(request.ifr_mtu)};
    return zx_array(r, out, 2);
  }
  if (op == 0) {
    char *name = argument_bytes(r, args, n, 1, NULL, "host.interfaces");
    unsigned index = if_nametoindex(name);
    int error = errno;
    free(name);
    if (!index) {
      errno = error;
      return failure(r);
    }
    ZxValue out[] = {zx_number(0), zx_number(index)};
    return zx_array(r, out, 2);
  }
  if (op == 1) {
    double index = argument_number(args, n, 1, "host.interfaces");
    char name[IF_NAMESIZE] = {0};
    if (!(index >= 0 && index <= UINT_MAX && floor(index) == index)) {
      errno = ENODEV;
      return failure(r);
    }
    if (!if_indextoname((unsigned)index, name)) {
      if (errno == ENXIO) {
        errno = ENODEV;
      }
      return failure(r);
    }
    ZxValue out[] = {zx_number(0), text_value(r, name)};
    return zx_array(r, out, 2);
  }
#if !defined(__ANDROID__) || __ANDROID_API__ >= 24
  if (op == 2 || op == 3) {
    return interface_list(r, op == 3);
  }
#endif
#else
  (void)args;
  (void)n;
#endif
  errno = ENOSYS;
  return failure(r);
}
#endif

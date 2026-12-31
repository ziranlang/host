/* Build as ZX and run on Linux x86-64. No build-machine feature constants. */
#include <errno.h>
#include <ziran_value.h>

static double field(zx_value reply, int i) {
  return zxv_as_number(zxv_get(reply, zxv_number(i)));
}

static zx_value machine(int kind, double index, double subleaf) {
  return zxv_call3(zxv_native("host.machine"), zxv_number(kind), zxv_number(index),
                   zxv_number(subleaf));
}

int main(void) {
  if (field(machine(5, -1, 0), 0) != EINVAL || field(machine(5, 0, 0.5), 0) != EINVAL ||
      field(machine(5, 4294967296.0, 0), 0) != EINVAL ||
      field(machine(6, 1, 0), 0) != EINVAL) {
    return 1;
  }
  zx_value info = machine(5, 1, 0);
  if (field(info, 0) || zxv_length(info) != 5) {
    return 2;
  }
  zx_value state = machine(6, 0, 0);
  if ((unsigned)field(info, 3) & (1u << 27)) {
    return field(state, 0) || zxv_length(state) != 3;
  }
  return field(state, 0) != ENOSYS;
}

import sys
import gc
import time
import machine
import esp
import esp32
import ubinascii

# Chip info: printed once
impl = sys.implementation
print("\n=== Chip info ===")
print("Platform: ", sys.platform)
print("Firmware: MicroPython", ".".join(str(v) for v in impl.version[:3]))
print("Board:    ", impl._machine)
print("CPU freq: ", machine.freq() // 1_000_000, "MHz")
print("Flash:    ", esp.flash_size() // (1024 * 1024), "MB")
print("Unique ID:", ubinascii.hexlify(machine.unique_id()).decode())

# Then repeat every 2 s: free memory + temperature
while True:
    gc.collect()
    free = gc.mem_free()
    used = gc.mem_alloc()
    temp = esp32.mcu_temperature()
    print("Free heap: {} bytes (used {}) | Temp: {} C".format(free, used, temp))
    time.sleep(2)

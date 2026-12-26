#!/usr/bin/env python3
"""Says how much flash and RAM a firmware uses, and fails when that is more than its budget.

Usage: check_size.py [--size arm-none-eabi-size] [--flash BYTES] [--ram BYTES] [--report-only] firmware.elf

Flash is what is programmed into the chip: code, constants and the initial values of variables. RAM is the variables;
the stack, which the linker script reserves, is listed apart, because how deep it gets depends on the application.
"""

import argparse
import subprocess
import sys


def sections(size_tool, firmware):
    """The sizes of the firmware's sections, by name, from `size -A`."""
    output = subprocess.run([size_tool, "-A", firmware], check=True, capture_output=True, text=True).stdout
    sizes = {}
    for line in output.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1].isdigit():
            sizes[parts[0]] = int(parts[1])
    return sizes


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("firmware")
    parser.add_argument("--size", default="arm-none-eabi-size", help="the size program of the toolchain")
    parser.add_argument("--flash", type=int, help="budget for flash, in bytes")
    parser.add_argument("--ram", type=int, help="budget for RAM without the stack, in bytes")
    parser.add_argument("--report-only", action="store_true", help="print the sizes and succeed")
    arguments = parser.parse_args()

    sizes = sections(arguments.size, arguments.firmware)
    flash = sizes.get(".text", 0) + sizes.get(".data", 0)
    ram = sizes.get(".data", 0) + sizes.get(".bss", 0)
    stack = sizes.get(".stack", 0)

    failed = False
    for name, used, budget in (("flash", flash, arguments.flash), ("RAM", ram, arguments.ram)):
        if budget is None or arguments.report_only:
            print("%-5s %6d bytes" % (name, used))
        else:
            over = used > budget
            failed = failed or over
            print("%-5s %6d bytes of %6d (%3d%%)%s" % (name, used, budget, 100 * used // budget,
                                                      "   OVER THE BUDGET" if over else ""))
    print("stack %6d bytes reserved" % stack)
    if failed:
        print("The firmware has outgrown its budget. Find out what grew (firmware.map lists every function) and "
              "either undo it or raise the budget in CMakeLists.txt on purpose.")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

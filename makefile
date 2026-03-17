# Makefile for IT87 Hardware Monitoring Driver

# Driver module
DRIVER = it87
DRIVER_SRC = $(DRIVER).c
DRIVER_OBJ = $(DRIVER).o

# CLI tool
CLI = fanctl
CLI_SRC = $(CLI).c

# Sensor reader utility
SENSORREADER = sensorreader
SENSORREADER_SRC = $(SENSORREADER).c

# Compiler and flags
CC = gcc
LD = ld

# Kernel module flags
KFLAGS = -D_KERNEL -m64 -mcmodel=kernel -mno-red-zone -ffreestanding \
         -nodefaultlibs -fno-builtin -fno-common -O2 -Wall
KINCLUDES = -I/usr/include

# Userspace flags
CFLAGS = -Wall -O2
LDFLAGS =

# Linker flags for kernel module
KLDFLAGS = -r

.PHONY: all driver cli sensorreader clean install

all: driver cli sensorreader

driver: $(DRIVER)

cli: $(CLI)

sensorreader: $(SENSORREADER)

# Build kernel module
$(DRIVER): $(DRIVER_OBJ)
	$(LD) $(KLDFLAGS) -o $(DRIVER) $(DRIVER_OBJ)

$(DRIVER_OBJ): $(DRIVER_SRC)
	$(CC) $(KFLAGS) $(KINCLUDES) -c $(DRIVER_SRC)

# Build CLI tool
$(CLI): $(CLI_SRC)
	$(CC) $(CFLAGS) -o $(CLI) $(CLI_SRC) $(LDFLAGS)

# Build sensor reader
$(SENSORREADER): $(SENSORREADER_SRC)
	$(CC) $(CFLAGS) -o $(SENSORREADER) $(SENSORREADER_SRC) $(LDFLAGS)

clean:
	rm -f $(DRIVER) $(DRIVER_OBJ) $(CLI) $(SENSORREADER)

# Install driver (requires root)
install:
	@echo "Installing driver..."
	cp $(DRIVER) /kernel/drv/amd64/
	cp $(DRIVER).conf /kernel/drv/
	add_drv $(DRIVER)
	@echo "Driver installed and loaded."

# Uninstall
uninstall:
	@echo "Uninstalling driver..."
	rem_drv $(DRIVER) 2>/dev/null
	rm -f /kernel/drv/amd64/$(DRIVER)
	rm -f /kernel/drv/$(DRIVER).conf
	@echo "Uninstall complete."

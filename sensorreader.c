/*
 * sensorreader - Read values from ksensor devices
 *
 * Usage:
 *   sensorreader <sensor_device>
 *
 * Example:
 *   sensorreader /dev/sensors/temperature/pch/ts.0
 *   sensorreader /dev/sensors/temperature/pch/vs.0
 */

#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <errno.h>
#include <string.h>
#include <sys/sensors.h>

static void
print_sensor(const char *path)
{
	int fd;
	sensor_ioctl_kind_t kind;
	sensor_ioctl_scalar_t scalar;
	int ret;
	
	fd = open(path, O_RDONLY);
	if (fd < 0) {
		fprintf(stderr, "Failed to open %s: %s\n", path, strerror(errno));
		exit(1);
	}
	
	/* Get sensor kind */
	if (ioctl(fd, SENSOR_IOCTL_KIND, &kind) != 0) {
		fprintf(stderr, "Failed to get sensor kind: %s\n", strerror(errno));
		close(fd);
		exit(1);
	}
	
	/* Read sensor value */
	if (ioctl(fd, SENSOR_IOCTL_SCALAR, &scalar) != 0) {
		fprintf(stderr, "Failed to read sensor: %s\n", strerror(errno));
		close(fd);
		exit(1);
	}
	
	close(fd);
	
	/* Print based on kind and unit */
	printf("%s: ", path);
	
	switch (kind.sik_kind) {
	case SENSOR_KIND_TEMPERATURE:
		/* Temperature in Celsius */
		printf("%d°C", scalar.sis_value);
		if (scalar.sis_unit == SENSOR_UNIT_CELSIUS) {
			printf(" (unit: Celsius)");
		}
		break;
		
	case SENSOR_KIND_VOLTAGE:
		/* Voltage in microvolts */
		if (scalar.sis_unit == SENSOR_UNIT_VOLTS) {
			double volts = scalar.sis_value / 1000000.0;
			printf("%.3fV (%lld µV)", volts, (long long)scalar.sis_value);
		} else {
			printf("%lld (unknown unit)", (long long)scalar.sis_value);
		}
		break;
		
	case SENSOR_KIND_CURRENT:
		printf("%lld µA", (long long)scalar.sis_value);
		break;
		
	default:
		printf("%lld (kind=%d, unit=%d)", 
		    (long long)scalar.sis_value, kind.sik_kind, scalar.sis_unit);
		break;
	}
	
	printf("\n");
}

static void
usage(const char *progname)
{
	fprintf(stderr, "Usage: %s <sensor_device> [sensor_device...]\n", progname);
	fprintf(stderr, "\nExamples:\n");
	fprintf(stderr, "  %s /dev/sensors/temperature/pch/ts.0\n", progname);
	fprintf(stderr, "  %s /dev/sensors/temperature/pch/vs.0\n", progname);
	fprintf(stderr, "  %s /dev/sensors/temperature/pch/*\n", progname);
	exit(1);
}

int
main(int argc, char *argv[])
{
	int i;
	
	if (argc < 2) {
		usage(argv[0]);
	}
	
	for (i = 1; i < argc; i++) {
		print_sensor(argv[i]);
	}
	
	return 0;
}

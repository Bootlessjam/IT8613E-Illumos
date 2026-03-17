/*
 * fanctl - Control utility for IT8613E hardware monitoring driver
 *
 * Usage:
 *   fanctl info                    - Show chip information
 *   fanctl fan <1-2>                - Show fan RPM
 *   fanctl pwm <1-2>                - Show PWM duty and mode
 *   fanctl set <1-2> <0-255>        - Set PWM duty (manual mode)
 *   fanctl set <1-2> <percent>%     - Set PWM duty as percentage
 *   fanctl auto <1-2>               - Restore PWM to automatic mode
 *   fanctl list                     - List all fans and PWMs
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <errno.h>

#define DEVICE_PATH "/devices/pseudo/it87@0:it87"

/* ioctl commands - must match kernel driver */
#define IT8613E_IOC        ('I' << 8)
#define IT8613E_GET_FAN    (IT8613E_IOC | 0x01)
#define IT8613E_GET_PWM    (IT8613E_IOC | 0x02)
#define IT8613E_SET_PWM    (IT8613E_IOC | 0x03)
#define IT8613E_SET_MODE   (IT8613E_IOC | 0x04)
#define IT8613E_GET_INFO   (IT8613E_IOC | 0x05)

typedef struct {
	uint8_t fan_num;
	uint16_t rpm;
} it87_fan_t;

typedef struct {
	uint8_t pwm_num;
	uint8_t duty;
	uint8_t mode;
} it87_pwm_t;

typedef struct {
	uint16_t chip_id;
	uint8_t num_fans;
	uint8_t num_pwms;
	uint8_t num_temps;
	uint8_t num_voltages;
} it87_info_t;

static void
usage(const char *progname)
{
	fprintf(stderr, "Usage:\n");
	fprintf(stderr, "  %s info                  - Show chip information\n", progname);
	fprintf(stderr, "  %s fan <1-2>             - Show fan RPM\n", progname);
	fprintf(stderr, "  %s pwm <1-2>             - Show PWM duty and mode\n", progname);
	fprintf(stderr, "  %s set <1-2> <0-255>     - Set PWM duty (manual mode)\n", progname);
	fprintf(stderr, "  %s set <1-2> <percent>%%  - Set PWM duty as percentage\n", progname);
	fprintf(stderr, "  %s auto <1-2>            - Restore to automatic mode\n", progname);
	fprintf(stderr, "  %s list                  - List all fans and PWMs\n", progname);
	fprintf(stderr, "\nExamples:\n");
	fprintf(stderr, "  %s fan 2                 - Show CPU fan speed\n", progname);
	fprintf(stderr, "  %s set 2 75%%             - Set CPU fan to 75%% speed\n", progname);
	fprintf(stderr, "  %s set 2 191             - Set CPU fan to 191/255\n", progname);
	fprintf(stderr, "  %s auto 2                - Restore CPU fan to automatic\n", progname);
	exit(1);
}

static int
get_info(int fd, it87_info_t *info)
{
	if (ioctl(fd, IT8613E_GET_INFO, info) < 0) {
		perror("ioctl IT8613E_GET_INFO");
		return -1;
	}
	return 0;
}

static int
get_fan(int fd, int fan_num, uint16_t *rpm)
{
	it87_fan_t fan_data;
	
	fan_data.fan_num = fan_num;
	if (ioctl(fd, IT8613E_GET_FAN, &fan_data) < 0) {
		perror("ioctl IT8613E_GET_FAN");
		return -1;
	}
	
	*rpm = fan_data.rpm;
	return 0;
}

static int
get_pwm(int fd, int pwm_num, uint8_t *duty, uint8_t *mode)
{
	it87_pwm_t pwm_data;
	
	pwm_data.pwm_num = pwm_num;
	if (ioctl(fd, IT8613E_GET_PWM, &pwm_data) < 0) {
		perror("ioctl IT8613E_GET_PWM");
		return -1;
	}
	
	*duty = pwm_data.duty;
	*mode = pwm_data.mode;
	return 0;
}

static int
set_pwm(int fd, int pwm_num, uint8_t duty)
{
	it87_pwm_t pwm_data;
	
	pwm_data.pwm_num = pwm_num;
	pwm_data.duty = duty;
	pwm_data.mode = 0;  /* manual */
	
	if (ioctl(fd, IT8613E_SET_PWM, &pwm_data) < 0) {
		perror("ioctl IT8613E_SET_PWM");
		return -1;
	}
	
	return 0;
}

static int
set_mode_auto(int fd, int pwm_num)
{
	it87_pwm_t pwm_data;
	
	pwm_data.pwm_num = pwm_num;
	pwm_data.mode = 1;  /* automatic */
	
	if (ioctl(fd, IT8613E_SET_MODE, &pwm_data) < 0) {
		perror("ioctl IT8613E_SET_MODE");
		return -1;
	}
	
	return 0;
}

static void
cmd_info(int fd)
{
	it87_info_t info;
	
	if (get_info(fd, &info) < 0)
		return;
	
	printf("Chip Information:\n");
	printf("  Chip ID:      0x%04x (IT8613E)\n", info.chip_id);
	printf("  Fans:         %d\n", info.num_fans);
	printf("  PWM outputs:  %d\n", info.num_pwms);
	printf("  Temperatures: %d\n", info.num_temps);
	printf("  Voltages:     %d\n", info.num_voltages);
}

static void
cmd_fan(int fd, int fan_num)
{
	uint16_t rpm;
	
	if (get_fan(fd, fan_num, &rpm) < 0)
		return;
	
	if (rpm == 0)
		printf("Fan %d: Not connected or stopped\n", fan_num);
	else
		printf("Fan %d: %d RPM\n", fan_num, rpm);
}

static void
cmd_pwm(int fd, int pwm_num)
{
	uint8_t duty, mode;
	int percent;
	
	if (get_pwm(fd, pwm_num, &duty, &mode) < 0)
		return;
	
	percent = (duty * 100) / 255;
	printf("PWM %d: %d/255 (%d%%) - Mode: %s\n",
	    pwm_num, duty, percent, mode ? "Automatic" : "Manual");
}

static void
cmd_set(int fd, int pwm_num, const char *value_str)
{
	int value;
	uint8_t duty;
	
	/* Check if value ends with '%' */
	if (value_str[strlen(value_str) - 1] == '%') {
		value = atoi(value_str);
		if (value < 0 || value > 100) {
			fprintf(stderr, "Error: Percentage must be 0-100\n");
			exit(1);
		}
		duty = (value * 255) / 100;
	} else {
		value = atoi(value_str);
		if (value < 0 || value > 255) {
			fprintf(stderr, "Error: Duty cycle must be 0-255\n");
			exit(1);
		}
		duty = value;
	}
	
	if (set_pwm(fd, pwm_num, duty) < 0)
		return;
	
	printf("PWM %d set to %d/255 (%d%%)\n", pwm_num, duty, (duty * 100) / 255);
	printf("Note: Fan is now in manual mode. Use 'auto %d' to restore automatic control.\n", pwm_num);
}

static void
cmd_auto(int fd, int pwm_num)
{
	if (set_mode_auto(fd, pwm_num) < 0)
		return;
	
	printf("PWM %d restored to automatic mode\n", pwm_num);
}

static void
cmd_list(int fd)
{
	it87_info_t info;
	uint16_t rpm;
	uint8_t duty, mode;
	int i, percent;
	
	if (get_info(fd, &info) < 0)
		return;
	
	printf("Fan Status:\n");
	for (i = 1; i <= info.num_fans; i++) {
		if (get_fan(fd, i, &rpm) == 0) {
			if (rpm > 0)
				printf("  Fan %d: %5d RPM\n", i, rpm);
			else
				printf("  Fan %d: Not connected\n", i);
		}
	}
	
	printf("\nPWM Status:\n");
	for (i = 1; i <= info.num_pwms; i++) {
		if (get_pwm(fd, i, &duty, &mode) == 0) {
			percent = (duty * 100) / 255;
			printf("  PWM %d: %3d/255 (%3d%%) - %s\n",
			    i, duty, percent, mode ? "Automatic" : "Manual");
		}
	}
}

int
main(int argc, char *argv[])
{
	int fd;
	
	if (argc < 2) {
		usage(argv[0]);
	}
	
	/* Open device */
	fd = open(DEVICE_PATH, O_RDWR);
	if (fd < 0) {
		perror("open " DEVICE_PATH);
		fprintf(stderr, "Make sure the it87 driver is loaded.\n");
		exit(1);
	}
	
	/* Parse command */
	if (strcmp(argv[1], "info") == 0) {
		cmd_info(fd);
	} else if (strcmp(argv[1], "fan") == 0) {
		if (argc < 3)
			usage(argv[0]);
		int fan_num = atoi(argv[2]);
		if (fan_num < 1 || fan_num > 2) {
			fprintf(stderr, "Error: Fan number must be 1-2\n");
			exit(1);
		}
		cmd_fan(fd, fan_num);
	} else if (strcmp(argv[1], "pwm") == 0) {
		if (argc < 3)
			usage(argv[0]);
		int pwm_num = atoi(argv[2]);
		if (pwm_num < 1 || pwm_num > 3) {
			fprintf(stderr, "Error: PWM number must be 1-3\n");
			exit(1);
		}
		cmd_pwm(fd, pwm_num);
	} else if (strcmp(argv[1], "set") == 0) {
		if (argc < 4)
			usage(argv[0]);
		int pwm_num = atoi(argv[2]);
		if (pwm_num < 1 || pwm_num > 3) {
			fprintf(stderr, "Error: PWM number must be 1-3\n");
			exit(1);
		}
		cmd_set(fd, pwm_num, argv[3]);
	} else if (strcmp(argv[1], "auto") == 0) {
		if (argc < 3)
			usage(argv[0]);
		int pwm_num = atoi(argv[2]);
		if (pwm_num < 1 || pwm_num > 3) {
			fprintf(stderr, "Error: PWM number must be 1-3\n");
			exit(1);
		}
		cmd_auto(fd, pwm_num);
	} else if (strcmp(argv[1], "list") == 0) {
		cmd_list(fd);
	} else {
		fprintf(stderr, "Error: Unknown command '%s'\n", argv[1]);
		usage(argv[0]);
	}
	
	close(fd);
	return 0;
}

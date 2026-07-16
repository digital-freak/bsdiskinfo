#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h> /* For getopt support */
#include "../include/bsdiskinfo.h"
#include "smart.h"  /* For get_attr_name dictionary definition */

/* Helper functions to print isolated blocks of device metrics */
static void print_identity(const char *disk_name, struct disk_properties *props);
static void print_mounts(const char *disk_name);
static void print_smart(const char *disk_name);

int main(int argc, char *argv[]) {
    int ch;
    bool flag_ident = false;
    bool flag_mount = false;
    bool flag_smart = false;

    /* Parse command line flags compliant with POSIX standard norms */
    while ((ch = getopt(argc, argv, "ims")) != -1) {
        switch (ch) {
            case 'i': flag_ident = true; break;
            case 'm': flag_mount = true; break;
            case 's': flag_smart = true; break;
            default:
                fprintf(stderr, "Usage: %s [-i] [-m] [-s] <base_disk> (e.g., ada0, da0)\n", argv[0]);
                return 1;
        }
    }

    /* Check if target device argument is present after options parsing loop */
    if (optind >= argc) {
        fprintf(stderr, "Error: Missing target disk device name.\n");
        fprintf(stderr, "Usage: %s [-i] [-m] [-s] <base_disk>\n", argv[0]);
        return 1;
    }

    const char *disk_name = argv[optind];

    /* Baseline validation: check if character device file node exists under /dev/ tree */
    if (!diskinfo_exists(disk_name)) {
        fprintf(stderr, "Error: Device '/dev/%s' does not exist or is not a character device node.\n", disk_name);
        return 1;
    }

    /* Fallback default behavior: if no explicit options specified, run identity query path */
    if (!flag_ident && !flag_mount && !flag_smart) {
        flag_ident = true;
    }

    /* Core execution routing logic pipeline based on active boolean switches */
    struct disk_properties props;
    bool props_loaded = false;

    if (flag_ident || flag_smart) {
        memset(&props, 0, sizeof(struct disk_properties));
        if (diskinfo_get_properties(disk_name, &props) == 0) {
            props_loaded = true;
        } else {
            fprintf(stderr, "Library warning: Failed to extract base hardware entity metadata properties.\n");
        }
    }

    if (flag_ident && props_loaded) {
        print_identity(disk_name, &props);
    }

    if (flag_mount) {
        print_mounts(disk_name);
    }

    if (flag_smart) {
        if (props_loaded && props.smart_supported == 1) {
            print_smart(disk_name);
        } else {
            printf("S.M.A.R.T. matrix print skipped for %s (subsystem not supported or inaccessible).\n\n", disk_name);
        }
    }

    return 0;
}

static void print_identity(const char *disk_name, struct disk_properties *props) {
    printf("=== START OF INFORMATION SECTION (%s) ===\n", disk_name);
    printf("Device Model:     %s\n", props->model);
    printf("Serial Number:    %s\n", props->serial);
    printf("Firmware Version: %s\n", props->fw_version);
    printf("LU WWN Device Id: %s\n", props->wwn);
    
    /* Display advanced ATA hardware descriptors unpacked by the core library */
    printf("Form Factor:      %s\n", props->form_factor);     /* Nominal physical unit size dimensions */
    printf("ATA Version:      %s\n", props->ata_version);     /* Major compliance standard tracking */
    printf("SATA Version:     %s\n", props->sata_version);    /* Signalling standard interface capabilities */
    printf("ATA Security:     %s\n", props->security_status); /* Operational hardware security locks state */
    
    printf("Determined Type:  %s\n", props->type_str);

    /* Render storage payload storage capacity with explicit units computing */
    double gib = (double)props->mediasize / (1024.0 * 1024.0 * 1024.0);
    if (gib >= 1024.0) {
        printf("User Capacity:    %llu bytes (%.2f TiB)\n", 
               (unsigned long long)props->mediasize, gib / 1024.0);
    } else {
        printf("User Capacity:    %llu bytes (%.2f GiB)\n", 
               (unsigned long long)props->mediasize, gib);
    }

    /* Print drive layout formatting boundaries details */
    printf("Sector Sizes:     %u bytes logical, %u bytes physical\n",
           props->logical_sector_size, props->physical_sector_size);

    /* Parse nominal motor spin rotation specs layout */
    if (props->rotation_rate == 0) {
        printf("Rotation Rate:    0 rpm (SSD)\n");
    } else if (props->rotation_rate > 0) {
        printf("Rotation Rate:    %d rpm\n", props->rotation_rate);
    } else {
        printf("Rotation Rate:    N/A\n");
    }

    /* Process core hardware diagnostic state indicators */
    if (props->smart_supported == 1) {
        printf("SMART Support:    Available\n");
        printf("SMART Status:     %s\n", props->smart_enabled == 1 ? "Enabled" : "Disabled");
    } else if (props->smart_supported == 0) {
        printf("SMART Support:    Not available\n");
    } else {
        printf("SMART Support:    N/A\n");
    }
    printf("=====================================================\n\n");
}

static void print_mounts(const char *disk_name) {
    printf("=== Active Mount Points for %s ===\n", disk_name);
    struct disk_mount mounts[MAX_MOUNTS];
    int mnt_count = diskinfo_get_mounts(disk_name, mounts, MAX_MOUNTS);
    
    if (mnt_count < 0) {
        fprintf(stderr, "Library returned runtime mount-error code: %d\n", mnt_count);
    } else if (mnt_count == 0) {
        printf("No active filesystem mounts discovered for this device.\n");
    } else {
        printf("%-12s %-25s %-10s\n", "Partition", "Mount Path", "Filesystem");
        printf("------------------------------------------------------\n");
        for (int i = 0; i < mnt_count; i++) {
            printf("%-12s %-25s %-10s\n", 
                   mounts[i].device, 
                   mounts[i].path, 
                   mounts[i].fstype);
        }
        printf("------------------------------------------------------\n");
        printf("Total partitions mounted: %d\n", mnt_count);
    }
    printf("\n");
}

static void print_smart(const char *disk_name) {
    printf("=== S.M.A.R.T. Attributes Matrix for %s ===\n", disk_name);
    struct smart_counter counters[30];
    
    int smart_count = diskinfo_get_smart_counters(disk_name, counters, 30);
    if (smart_count < 0) {
        fprintf(stderr, "Library failed to fetch S.M.A.R.T. counters, error code: %d\n", smart_count);
    } else if (smart_count == 0) {
        printf("No active S.M.A.R.T. records returned by the device firmware.\n");
    } else {
        printf("%-4s %-28s %-5s %-5s %-32s\n", "ID", "Attribute Name", "Value", "Worst", "Raw Value");
        printf("-----------------------------------------------------------------------------------------\n");
        for (int i = 0; i < smart_count; i++) {
            printf("0x%02X %-28s %-5u %-5u ",
                   counters[i].id,
                   get_attr_name(counters[i].id),
                   counters[i].value,
                   counters[i].worst);

            /* Enhanced bitmask validation ensuring safe Seagate telemetry unpacking bounds */
            if (counters[i].id == 190) { /* Airflow_Temperature_Cel */
                int cur = (int)(counters[i].raw_val & 0xFF);
                int min = (int)((counters[i].raw_val >> 16) & 0xFF);
                int max = (int)((counters[i].raw_val >> 24) & 0xFF);
                
                if (min > 0 && max > 0 && max < 120 && min < max) {
                    printf("%-12llu (Min/Max %d/%d)\n", (unsigned long long)counters[i].raw_val, min, max);
                } else {
                    printf("%-12llu (%d)\n", (unsigned long long)counters[i].raw_val, cur);
                }
            } 
            else if (counters[i].id == 194) { /* Temperature_Celsius */
                int cur = (int)(counters[i].raw_val & 0xFF);
                int min_lifetime = (int)((counters[i].raw_val >> 32) & 0xFF); /* Fixed strict & 0xFF byte-4 alignment masking */
                int max_lifetime = (int)((counters[i].raw_val >> 40) & 0xFF); /* Fixed strict & 0xFF byte-5 alignment masking */

                /* Fix for Toshiba/Samsung layouts where byte 4 is Max and byte 5 is empty */
                if (min_lifetime > 0 && max_lifetime == 0) {
                    max_lifetime = min_lifetime;
                    min_lifetime = 0;
                }

                if (min_lifetime > 0 && min_lifetime < 100) {
                    if (max_lifetime > 0 && max_lifetime < 100 && max_lifetime > min_lifetime) {
                        printf("%-12llu (Min/Max %d/%d)\n", (unsigned long long)counters[i].raw_val, min_lifetime, max_lifetime);
                    } else {
                        printf("%-12llu (Lifetime Min %d)\n", (unsigned long long)counters[i].raw_val, min_lifetime);
                    }
                } else {
                    printf("%-12llu (%d)\n", (unsigned long long)counters[i].raw_val, cur);
                }
            } 
            else {
                printf("%-12llu (0x%012llx)\n",
                       (unsigned long long)counters[i].raw_val,
                       (unsigned long long)counters[i].raw_val);
            }
        }
        printf("-----------------------------------------------------------------------------------------\n");
        printf("Total active S.M.A.R.T. metrics extracted: %d\n", smart_count);
    }
    printf("\n");
}


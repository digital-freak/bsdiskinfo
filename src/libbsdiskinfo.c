/*-
 * Copyright (c) 2026 Sergey Kiselev <root@dc365.ru>
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

#ifndef __FreeBSD__
#error "This library is FreeBSD-specific and cannot be compiled on this platform."
#endif

#define _GNU_SOURCE /* For strcasestr support */

#include <errno.h>
#include <sys/param.h>
#include <sys/ucred.h>
#include <sys/mount.h>
#include <sys/disk.h>
#include <sys/ioctl.h>
#include <sys/ata.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdint.h>
#include <ctype.h>
#include <stdbool.h>

/* FreeBSD CAM (Common Access Method) userland library interfaces */
#include <cam/cam.h>
#include <cam/cam_ccb.h>
#include <cam/scsi/scsi_all.h>
#include <camlib.h>

/* Project headers */
#include "../include/bsdiskinfo.h"
#include "smart.h"

#define SHORT_INQUIRY_LENGTH 36

/* Simple structure used to sort array components alphabetically via qsort API */
typedef struct {
    char name[MNAMELEN];
    int original_index; /* Keeps track of mntbuf record position after alphabetical sorting */
} MountSortKey;

/* 
 * Cleans up trailing spaces and non-printable junk from SCSI inquiry strings.
 */
static void clean_scsi_str(char *str) {
    if (!str) return;
    int i = (int)strlen(str) - 1;
    while (i >= 0 && (isspace((unsigned char)str[i]) || str[i] == '\0')) {
        str[i] = '\0';
        i--;
    }
}

/* 
 * Fixes word-byte-swapping in raw ATA identity blocks, trims trailing padding,
 * and strips leading whitespaces safely.
 */
static void ata_str_fix(char *str, size_t len) {
    if (!str || len < 2) return;
    
    /* Step 1: Fix word-byte-swapping */
    for (size_t i = 0; i < len - 1; i += 2) {
        char tmp = str[i];
        str[i] = str[i + 1];
        str[i + 1] = tmp;
    }
    
    /* Step 2: Trim trailing whitespaces and junk from the end */
    int i = (int)len - 1;
    while (i >= 0 && (isspace((unsigned char)str[i]) || str[i] == '\0' || str[i] == '\n' || str[i] == '\r')) {
        str[i] = '\0';
        i--;
    }

    /* Step 3: Strip leading whitespaces (Seagate specific padding) */
    char *start = str;
    while (*start && isspace((unsigned char)*start)) {
        start++;
    }

    /* If leading spaces were found, shift the string to the left */
    if (start != str) {
        size_t shift_len = strlen(start);
        memmove(str, start, shift_len + 1); /* +1 to copy the trailing '\0' */
    }
}

/* 
 * Extracts base drive token name from slice/partition maps (e.g. "ada0p1" -> "ada0").
 */
static void get_base_disk(const char *dev_name, char *base_buf, size_t buf_len) {
    if (!dev_name || !base_buf || buf_len == 0) return;
    strlcpy(base_buf, dev_name, buf_len);
    char *p = base_buf;
    while (*p && !(*p >= '0' && *p <= '9')) p++; /* Skip leading letters */
    while (*p && (*p >= '0' && *p <= '9')) p++;   /* Skip index digits */
    if (*p) *p = '\0';                             /* Chop partition suffixes */
}

/*
 * Public API: Verifies if the requested base device token node exists under /dev/.
 */
bool diskinfo_exists(const char *base_disk) {
    if (!base_disk || strlen(base_disk) == 0) return false;

    char path[MAXPATHLEN];
    struct stat st;

    snprintf(path, sizeof(path), "/dev/%s", base_disk);
    if (stat(path, &st) == 0) {
        /* Ensure it is actually a character device node (standard for FreeBSD disks) */
        if (S_ISCHR(st.st_mode)) {
            return true;
        }
    }
    return false;
}

/* Comparison callback function for alphabetical qsort */
static int compare_mount_strings(const void *a, const void *b) {
    return strcmp(((MountSortKey *)a)->name, ((MountSortKey *)b)->name);
}

/*
 * Public API: Traverses active system mount points table to extract components matching base disk token.
 * Populates mounts_out sequence array buffer up to max_mounts threshold limit.
 * Returns count of extracted objects or a negative error runtime code on failures.
 */
int diskinfo_get_mounts(const char *base_disk, struct disk_mount *mounts_out, int max_mounts) {
    if (!base_disk || !mounts_out || max_mounts <= 0) {
        return -1; /* Invalid arguments */
    }

    struct statfs *mntbuf = NULL;
    int num_mounts = getfsstat(NULL, 0, MNT_NOWAIT);
    if (num_mounts <= 0) {
        return 0; /* No active mounts found or system call failed */
    }

    /* Allocate buffer with minor padding safety bounds */
    size_t bufsize = (num_mounts + 4) * sizeof(struct statfs);
    mntbuf = malloc(bufsize);
    if (!mntbuf) {
        return -2; /* Memory allocation failure */
    }

    /* Perform the actual data fetch from kernel structures */
    num_mounts = getfsstat(mntbuf, bufsize, MNT_NOWAIT);
    if (num_mounts <= 0) {
        free(mntbuf);
        return 0;
    }

    /* Local stack storage for sorting target slice structures */
    MountSortKey sort_keys[MAX_MOUNTS];
    int match_count = 0;

    /* First pass: discover and filter partitions belonging to the current base_disk */
    for (int m = 0; m < num_mounts; m++) {
        char *dev_name = mntbuf[m].f_mntfromname;

        /* Strip the leading "/dev/" prefix if present */
        if (strncmp(dev_name, "/dev/", 5) == 0) {
            dev_name += 5;
        }

        char disk_token[MNAMELEN];
        get_base_disk(dev_name, disk_token, sizeof(disk_token));

        /* Match found, record metadata details inside temporary sorting array bounds */
        if (strcmp(disk_token, base_disk) == 0) {
            if (match_count < MAX_MOUNTS && match_count < max_mounts) {
                strlcpy(sort_keys[match_count].name, dev_name, sizeof(sort_keys[match_count].name));
                sort_keys[match_count].original_index = m;
                match_count++;
            }
        }
    }

    /* Apply alphabetical sort order across intercepted drive partition slices */
    if (match_count > 1) {
        qsort(sort_keys, match_count, sizeof(MountSortKey), compare_mount_strings);
    }

    /* Second pass: pack sorted records straight into the destination buffer exported API */
    for (int i = 0; i < match_count; i++) {
        int orig_idx = sort_keys[i].original_index;
        char *dev_name = mntbuf[orig_idx].f_mntfromname;

        if (strncmp(dev_name, "/dev/", 5) == 0) {
            dev_name += 5;
        }

        strlcpy(mounts_out[i].device, dev_name, sizeof(mounts_out[i].device));
        strlcpy(mounts_out[i].path, mntbuf[orig_idx].f_mntonname, sizeof(mounts_out[i].path));
        strlcpy(mounts_out[i].fstype, mntbuf[orig_idx].f_fstypename, sizeof(mounts_out[i].fstype));
    }

    free(mntbuf);
    return match_count; /* Return absolute count of populated records */
}

/*
 * Extracts advanced ATA/SATA hardware descriptor properties from
 * the provided native IDENTIFY parameter blocks.
 */
static void parse_advanced_ata_fields(struct ata_params *buf, struct disk_properties *props) {
    /* Base internal storage fields configuration */
    uint16_t ff = buf->form_factor;
    uint16_t major = buf->version_major;
    uint16_t transport = buf->transport_major; /* Word 222: Transport Major Revision Number */
    uint16_t sata_cap = buf->satacapabilities;   /* Word 76: SATA Capabilities descriptor */
    uint16_t sec = buf->security_status;        /* Word 128: ATA Security Feature Set state */

    /* 1. Form Factor dimensions handling (Word 168) */
    if (ff == 2) strlcpy(props->form_factor, "3.5 inches", sizeof(props->form_factor));
    else if (ff == 3) strlcpy(props->form_factor, "2.5 inches", sizeof(props->form_factor));
    else if (ff == 4) strlcpy(props->form_factor, "1.8 inches", sizeof(props->form_factor));
    else if (ff == 5) strlcpy(props->form_factor, "less than 1.8", sizeof(props->form_factor));
    else strlcpy(props->form_factor, "N/A", sizeof(props->form_factor));

    /* 2. Major ATA Version standard handling (Word 80 & Word 222 Transport Framework) */
    if (major == 0xFFFF || major == 0x0000) {
        fprintf(stderr, "[WARNING] ATA Version unreadable: Word 80 reports invalid boundary (0x%04X)\n", major);
        strlcpy(props->ata_version, "Unknown (Invalid Word 80)", sizeof(props->ata_version));
    }
    /*
     * Detect actual ATA/ACS revision specification standard level by
     * cross-verifying backward-compatible Word 80 flags against physical Word 222 transport bits.
     */
    else if ((major & (1 << 14)) || ((major & (1 << 11)) && (transport & 0x1000) && (transport & 0x0040))) {
        strlcpy(props->ata_version, "ACS-4", sizeof(props->ata_version));
    } else if ((major & (1 << 13)) || ((major & (1 << 10)) && (transport & 0x1000))) {
        strlcpy(props->ata_version, "ACS-3", sizeof(props->ata_version));
    } else if (major & (1 << 12)) {
        strlcpy(props->ata_version, "ACS-2", sizeof(props->ata_version));
    } else if ((major & (1 << 11)) || (major & (1 << 8))) {
        strlcpy(props->ata_version, "ATA8-ACS", sizeof(props->ata_version));
    } else if (major & (1 << 7)) {
        strlcpy(props->ata_version, "ATA/ATAPI-7", sizeof(props->ata_version));
    } else if (major & (1 << 6)) {
        strlcpy(props->ata_version, "ATA/ATAPI-6", sizeof(props->ata_version));
    } else {
        snprintf(props->ata_version, sizeof(props->ata_version), "ATA Minor/Legacy (0x%04X)", major);
    }

    /* 3. Serial ATA Capabilities layout tracing (Word 76 & Word 222 Context) */
    if (sata_cap == 0xFFFF || sata_cap == 0x0000) {
        strlcpy(props->sata_version, "Not a SATA device", sizeof(props->sata_version));
    } else {
        const char *ver = "SATA";

        if (transport != 0xFFFF && transport != 0x0000 && (transport & 0x1000)) {
            if (strcmp(props->ata_version, "ACS-4") == 0) {
                if ((transport & (1 << 6)) && (transport & 0x0100)) {
                    ver = "SATA 3.3";
                } else {
                    ver = "SATA 3.2";
                }
            } else if (strcmp(props->ata_version, "ACS-3") == 0) {
                ver = "SATA 3.1";
            } else {
                if (sata_cap & 0x0006) ver = "SATA 3.0";
                else if (sata_cap & 0x0004) ver = "SATA 2.6";
                else if (sata_cap & 0x0002) ver = "SATA 1.0a";
            }
        } else {
            if (sata_cap & 0x0006) ver = "SATA 3.0";
            else if (sata_cap & 0x0004) ver = "SATA 2.6";
            else if (sata_cap & 0x0002) ver = "SATA 1.0a";
        }

        if (sata_cap & 0x0006) {
            snprintf(props->sata_version, sizeof(props->sata_version), "%s, 6.0 Gb/s", ver);
        } else if (sata_cap & 0x0004) {
            snprintf(props->sata_version, sizeof(props->sata_version), "%s, 3.0 Gb/s", ver);
        } else {
            snprintf(props->sata_version, sizeof(props->sata_version), "%s, 1.5 Gb/s", ver);
        }
    }

    /* 4. ATA Security Feature Set state validation (Word 128) */
    if (!(sec & 0x0001)) {
        strlcpy(props->security_status, "Disabled", sizeof(props->security_status));
    } else if (sec & 0x0004) {
        strlcpy(props->security_status, "LOCKED", sizeof(props->security_status));
    } else if (sec & 0x0008) {
        strlcpy(props->security_status, "FROZEN", sizeof(props->security_status));
    } else {
        strlcpy(props->security_status, "NOT FROZEN", sizeof(props->security_status));
    }
}

/*
 * Internal helper to query the device via FreeBSD libcam.
 * Handles SCSI SAT Pass-Through (16) for 'da' devices and native ATA for 'ada' devices.
 * Populates advanced hardware descriptors inside the exported properties structure.
 */
static void query_cam_properties(
    const char *base_disk,
    struct disk_properties *props,
    int *is_removable,
    int *is_ssd,
    int *pt_failed
) {
    struct cam_device *cam_dev = NULL;
    union ccb *ccb = NULL;
    struct ata_params *ident_buf = NULL;
    uint8_t *inq_buf = NULL;

    *pt_failed = 0;

    /* Pre-initialize advanced hardware descriptors with default values */
    strlcpy(props->form_factor, "N/A", sizeof(props->form_factor));
    strlcpy(props->ata_version, "N/A", sizeof(props->ata_version));
    strlcpy(props->sata_version, "N/A", sizeof(props->sata_version));
    strlcpy(props->security_status, "N/A", sizeof(props->security_status));

    /* CRITICAL Check: Permissions routing validation */
    cam_dev = cam_open_device(base_disk, O_RDWR);
    if (cam_dev == NULL) {
        if (errno == EACCES || errno == EPERM) {
            fprintf(stderr, "[ERROR] %s: Permission denied. Accessing libcam transport layers requires root privileges (run with sudo).\n", base_disk);
        } else {
            fprintf(stderr, "[ERROR] %s: Failed to open CAM device node (errno: %d)\n", base_disk, errno);
        }
        return;
    }

    /* CRITICAL: Must use O_RDWR for transport-layer commands execution path to unlock */
    cam_dev = cam_open_device(base_disk, O_RDWR);
    if (cam_dev == NULL) return;

    ccb = cam_getccb(cam_dev);
    if (ccb == NULL) {
        cam_close_device(cam_dev);
        return;
    }

    ident_buf = calloc(1, sizeof(struct ata_params));
    if (ident_buf == NULL) {
        free(ident_buf);
        cam_freeccb(ccb); cam_close_device(cam_dev);
        return;
    }

    /* --- PROTOCOL BRANCH 1: USB / SCSI Direct Access Devices (da) --- */
    if (strncmp(base_disk, "da", 2) == 0) {
        inq_buf = calloc(1, sizeof(struct scsi_inquiry_data));
        if (inq_buf == NULL) {
            free(ident_buf); cam_freeccb(ccb); cam_close_device(cam_dev);
            return;
        }

        /* 1a: SCSI INQUIRY */
        memset(&ccb->csio, 0, sizeof(struct ccb_scsiio));
        struct scsi_inquiry_data *inq_data = (struct scsi_inquiry_data *)inq_buf;
        cam_fill_csio(&ccb->csio, 2, NULL, CAM_DIR_IN, CAM_TAG_ACTION_NONE, 
                      (uint8_t *)inq_data, SHORT_INQUIRY_LENGTH, SSD_FULL_SIZE, 6, 5000);
        ccb->csio.cdb_io.cdb_bytes[0] = INQUIRY;
        ccb->csio.cdb_io.cdb_bytes[4] = SHORT_INQUIRY_LENGTH;

        if (cam_send_ccb(cam_dev, ccb) == 0 && (ccb->ccb_h.status & CAM_STATUS_MASK) == CAM_REQ_CMP) {
            if ((inq_data->device & SID_RMB) != 0) *is_removable = 1;
            char vendor[9], product[17];
            snprintf(vendor, sizeof(vendor), "%.8s", inq_data->vendor);
            snprintf(product, sizeof(product), "%.16s", inq_data->product);
            clean_scsi_str(vendor); clean_scsi_str(product);
            snprintf(props->model, sizeof(props->model), "%s %s", vendor, product);
        }

        /* 1b: SCSI SAT ATA PASS-THROUGH (16) -> IDENTIFY */
        cam_freeccb(ccb); ccb = cam_getccb(cam_dev);
        if (ccb != NULL) {
            memset(&ccb->csio, 0, sizeof(struct ccb_scsiio));
            cam_fill_csio(&ccb->csio, 2, NULL, CAM_DIR_IN, CAM_TAG_ACTION_NONE, 
                          (uint8_t *)ident_buf, sizeof(struct ata_params), SSD_FULL_SIZE, 16, 5000);

            uint8_t *cdb = ccb->csio.cdb_io.cdb_bytes;
            cdb[0] = 0x85; cdb[1] = 4 << 1; cdb[2] = 0x08 | 0x02; cdb[4] = 1; cdb[14] = 0xEC;

            int success = (cam_send_ccb(cam_dev, ccb) == 0 && (ccb->ccb_h.status & CAM_STATUS_MASK) == CAM_REQ_CMP);

            if (success && ident_buf->model[0] == 0) {
                success = 0;
            }

            if (!success) {
                /*
                 * FALLBACK: 16-byte frame returned an empty layout.
                 * Downgrade transport to 12-byte ATA PASS-THROUGH (12) for legacy JMicron bridges.
                 */
                memset(&ccb->csio, 0, sizeof(struct ccb_scsiio));
                cam_fill_csio(&ccb->csio, 2, NULL, CAM_DIR_IN, CAM_TAG_ACTION_NONE,
                              (uint8_t *)ident_buf, sizeof(struct ata_params), SSD_FULL_SIZE, 12, 5000);

                uint8_t *cdb12 = ccb->csio.cdb_io.cdb_bytes;
                cdb12[0] = 0xA1; cdb12[1] = 4 << 1; cdb12[2] = 0x2E; cdb12[4] = 1; cdb12[9] = 0xEC;

                if (cam_send_ccb(cam_dev, ccb) == 0) {
                    uint32_t cam_status = ccb->ccb_h.status & CAM_STATUS_MASK;
                    if (cam_status == CAM_REQ_CMP || cam_status == CAM_SCSI_STATUS_ERROR) {
                        success = 1;
                    }
                }

                /* Filter out fake success on SAT(12) loop as well */
                if (success && ident_buf->model[0] == 0) {
                    success = 0;
                }
            }

            if (success) {
                /* Extract Identity Block Data fields */
                char real_model[41];
                memcpy(real_model, ident_buf->model, sizeof(ident_buf->model));
                real_model[sizeof(ident_buf->model)] = '\0';
                ata_str_fix(real_model, sizeof(real_model));
                if (strlen(real_model) > 0) strlcpy(props->model, real_model, sizeof(props->model));

                char real_serial[21];
                memcpy(real_serial, ident_buf->serial, sizeof(ident_buf->serial));
                real_serial[sizeof(ident_buf->serial)] = '\0';
                ata_str_fix(real_serial, sizeof(real_serial));
                if (strlen(real_serial) > 0) strlcpy(props->serial, real_serial, sizeof(props->serial));

                char real_fw[9];
                memcpy(real_fw, ident_buf->revision, sizeof(ident_buf->revision));
                real_fw[sizeof(ident_buf->revision)] = '\0';
                ata_str_fix(real_fw, sizeof(real_fw));
                if (strlen(real_fw) > 0) strlcpy(props->fw_version, real_fw, sizeof(props->fw_version));

                /* Parse LU WWN Device ID */
                uint64_t wwn_val = 0;
                for (int w = 0; w < 4; w++) {
                    wwn_val |= ((uint64_t)ident_buf->wwn[w]) << ((3 - w) * 16);
                }
                if (wwn_val != 0) snprintf(props->wwn, sizeof(props->wwn), "%016llx", (unsigned long long)wwn_val);
                else strlcpy(props->wwn, "N/A", sizeof(props->wwn));

                /* Parse Rotation Rate and SSD state flags */
                if (ident_buf->media_rotation_rate == 1) {
                    props->rotation_rate = 0;
                    *is_ssd = 1;
                } else if (ident_buf->media_rotation_rate > 1 && ident_buf->media_rotation_rate < 0xFFFF) {
                    props->rotation_rate = ident_buf->media_rotation_rate;
                    *is_ssd = 0;
                } else {
                    props->rotation_rate = -1;
                    *is_ssd = 0;
                }

                /* Parse advanced hardware descriptors from the verified buffer */
                parse_advanced_ata_fields(ident_buf, props);

                /* Parse Sector Sizes (Word 106: Physical sector size / Advanced Format) */
                if ((ident_buf->pss & 0x4000) && (ident_buf->pss & 0x2000)) {
                    props->physical_sector_size = props->logical_sector_size * (1 << (ident_buf->pss & 0x000F));
                } else {
                    props->physical_sector_size = props->logical_sector_size;
                }

                /* Parse S.M.A.R.T. enablement states */
                if (ident_buf->support.command1 & 0x0001) {
                    props->smart_supported = 1;
                    props->smart_enabled = (ident_buf->enabled.command1 & 0x0001) ? 1 : 0;
                } else {
                    props->smart_supported = 0; props->smart_enabled = 0;
                }
            } else {
                fprintf(stderr, "[ERROR] %s: ATA Pass-Through rejected or returned empty payload (hardware timeout/fault)\n", base_disk);
                *pt_failed = 1;
            }
        }

        free(inq_buf);
    }
    /* --- PROTOCOL BRANCH 2: Native SATA/ATA Devices (ada) --- */
    else if (strncmp(base_disk, "ada", 3) == 0) {
        /* 2a: Pure ATA IDENTIFY */
        memset(&ccb->ataio, 0, sizeof(struct ccb_ataio));
        ccb->ccb_h.func_code = XPT_ATA_IO; ccb->ccb_h.flags = CAM_DIR_IN; ccb->ccb_h.timeout = 5000;
        ccb->ataio.data_ptr = (uint8_t *)ident_buf; ccb->ataio.dxfer_len = sizeof(struct ata_params);
        ccb->ataio.cmd.command = 0xEC;

        if (cam_send_ccb(cam_dev, ccb) == 0 && (ccb->ccb_h.status & CAM_STATUS_MASK) == CAM_REQ_CMP) {
            if (ident_buf->model[0] == 0) {
                fprintf(stderr, "[ERROR] %s: IDENTIFY DEVICE returned empty payload (hardware fault)\n", base_disk);
            } else {
                char real_model[41];
                memcpy(real_model, ident_buf->model, sizeof(ident_buf->model));
                real_model[sizeof(ident_buf->model)] = '\0';
                ata_str_fix(real_model, sizeof(real_model));
                if (strlen(real_model) > 0) strlcpy(props->model, real_model, sizeof(props->model));

                char real_serial[21];
                memcpy(real_serial, ident_buf->serial, sizeof(ident_buf->serial));
                real_serial[sizeof(ident_buf->serial)] = '\0';
                ata_str_fix(real_serial, sizeof(real_serial));
                if (strlen(real_serial) > 0) strlcpy(props->serial, real_serial, sizeof(props->serial));

                char real_fw[9];
                memcpy(real_fw, ident_buf->revision, sizeof(ident_buf->revision));
                real_fw[sizeof(ident_buf->revision)] = '\0';
                ata_str_fix(real_fw, sizeof(real_fw));
                if (strlen(real_fw) > 0) strlcpy(props->fw_version, real_fw, sizeof(props->fw_version));

                /* Parse LU WWN Device ID */
                uint64_t wwn_val = 0;
                for (int w = 0; w < 4; w++) {
                    wwn_val |= ((uint64_t)ident_buf->wwn[w]) << ((3 - w) * 16);
                }
                if (wwn_val != 0) snprintf(props->wwn, sizeof(props->wwn), "%016llx", (unsigned long long)wwn_val);
                else strlcpy(props->wwn, "N/A", sizeof(props->wwn));

                /* Parse Rotation Rate and SSD state flags */
                if (ident_buf->media_rotation_rate == 1) {
                    props->rotation_rate = 0;
                    *is_ssd = 1;
                } else if (ident_buf->media_rotation_rate > 1 && ident_buf->media_rotation_rate < 0xFFFF) {
                    props->rotation_rate = ident_buf->media_rotation_rate;
                    *is_ssd = 0;
                } else {
                    props->rotation_rate = -1;
                    *is_ssd = 0;
                }

                /* Parse advanced hardware descriptors from the direct AHCI buffer */
                parse_advanced_ata_fields(ident_buf, props);

                /* Parse Sector Sizes (Word 106: Physical sector size / Advanced Format) */
                if ((ident_buf->pss & 0x4000) && (ident_buf->pss & 0x2000)) {
                    props->physical_sector_size = props->logical_sector_size * (1 << (ident_buf->pss & 0x000F));
                } else {
                    props->physical_sector_size = props->logical_sector_size;
                }

                /* Parse S.M.A.R.T. enablement states */
                if (ident_buf->support.command1 & 0x0001) {
                    props->smart_supported = 1;
                    props->smart_enabled = (ident_buf->enabled.command1 & 0x0001) ? 1 : 0;
                } else {
                    props->smart_supported = 0; props->smart_enabled = 0;
                }
            }
        } else {
            fprintf(stderr, "[ERROR] %s: Native ATA IDENTIFY command rejected by the controller\n", base_disk);
        }
    }

    /* Clean up allocated heap memory buffers */
    free(ident_buf);

    /* Clean up CAM library active descriptors */
    if (ccb != NULL) {
        cam_freeccb(ccb);
    }
    cam_close_device(cam_dev);
}

/*
 * Public API: Fetches thorough hardware metadata descriptions from a physical storage target.
 * Fills out the provided props target pointer structure. Returns 0 on success.
 */
int diskinfo_get_properties(const char *base_disk, struct disk_properties *props) {
    if (!base_disk || !props) {
        return -1; /* Invalid arguments */
    }

    /* Initialize target structure fields with defensive baseline defaults */
    memset(props, 0, sizeof(struct disk_properties));
    strlcpy(props->model, "Generic Drive", sizeof(props->model));
    strlcpy(props->type_str, "unknown", sizeof(props->type_str));
    props->rotation_rate = -1;
    props->smart_supported = -1;
    props->smart_enabled = -1;
    props->logical_sector_size = 512;  /* Traditional sector fallback */
    props->physical_sector_size = 512;

    /* Pre-classify known native controller prefixes based on string tokens */
    if (strncmp(base_disk, "nvme", 4) == 0 || strncmp(base_disk, "nvd", 3) == 0) {
        strlcpy(props->type_str, "nvme", sizeof(props->type_str));
    } else if (strncmp(base_disk, "mmcsd", 5) == 0) {
        strlcpy(props->type_str, "sdcard", sizeof(props->type_str));
    }

    /* Step 1: Open device node path via standard GEOM layers */
    char path[MAXPATHLEN];
    snprintf(path, sizeof(path), "/dev/%s", base_disk);

    int fd = open(path, O_RDONLY);
    if (fd >= 0) {
        /* Fetch GEOM framework generic string description */
        struct diocgattr_arg arg;
        memset(&arg, 0, sizeof(arg));
        strlcpy(arg.name, "GEOM::descr", sizeof(arg.name));
        arg.len = sizeof(arg.value.str);
        
        if (ioctl(fd, DIOCGATTR, &arg) == 0 && strlen(arg.value.str) > 0) {
            strlcpy(props->model, arg.value.str, sizeof(props->model));
        }

        /* Extract absolute media size capacity parameters */
        ioctl(fd, DIOCGMEDIASIZE, &props->mediasize);

        /* Extract standard logical sector dimensions from kernel geometry */
        unsigned int sector_size = 0;
        if (ioctl(fd, DIOCGSECTORSIZE, &sector_size) == 0 && sector_size > 0) {
            props->logical_sector_size = sector_size;
            props->physical_sector_size = sector_size; /* Baseline identity */
        }
        close(fd);
    }

    /* Flags needed to track low-level CAM protocol evaluation internals */
    int is_removable = 0;
    int is_ssd = 0;
    int pt_failed = 0;

    /* Step 2: Trigger hardware inquiry pipelines for eligible CAM subsystems */
    if (strncmp(base_disk, "ada", 3) == 0 || strncmp(base_disk, "da", 2) == 0) {
        query_cam_properties(base_disk, props, &is_removable, &is_ssd, &pt_failed);
    }

    /* Step 3: Enforce final high-level strict drive type classification rules */
    if (strcmp(props->type_str, "unknown") == 0) {
        if (strncmp(base_disk, "da", 2) == 0) {
            /* Heuristic analysis: evaluate if device behaves as an external card reader */
            if (is_removable && (strcasestr(props->model, "reader") != NULL || 
                                 strcasestr(props->model, "card")   != NULL || 
                                 strcasestr(props->model, "sd/")    != NULL)) {
                strlcpy(props->type_str, "sdcard", sizeof(props->type_str));
            } else if (is_removable || pt_failed) {
                strlcpy(props->type_str, "usb", sizeof(props->type_str));
            } else if (is_ssd) {
                strlcpy(props->type_str, "usbssd", sizeof(props->type_str));
            } else {
                strlcpy(props->type_str, "usdhdd", sizeof(props->type_str));
            }
        } else if (strncmp(base_disk, "ada", 3) == 0) {
            if (is_ssd) {
                strlcpy(props->type_str, "ssd", sizeof(props->type_str));
            } else {
                strlcpy(props->type_str, "hdd", sizeof(props->type_str));
            }
        }
    }

    return 0; /* Operation completed successfully */
}

/*
 * Public API: Requests raw S.M.A.R.T. memory structures via CAM userland subsystem interface layers.
 * Unpacks entries straight into counters_out structural array up to max_counters.
 * Returns absolute count of loaded valid records or negative error bounds code on runtime failures.
 */
int diskinfo_get_smart_counters(const char *base_disk, struct smart_counter *counters_out, int max_counters) {
    if (!base_disk || !counters_out || max_counters <= 0) {
        return -1; /* Invalid arguments */
    }

    struct cam_device *cam_dev = NULL;
    union ccb *ccb = NULL;
    struct smart_values *smart_buf = NULL;
    bool data_fetched = false;

    /* CRITICAL: Must use O_RDWR for transport-layer commands execution path to unlock */
    cam_dev = cam_open_device(base_disk, O_RDWR);
    if (cam_dev == NULL) {
        return -2; /* Failed to open device via libcam */
    }

    ccb = cam_getccb(cam_dev);
    if (ccb == NULL) {
        cam_close_device(cam_dev);
        return -3; /* CCB allocation failure */
    }

    smart_buf = calloc(1, sizeof(struct smart_values));
    if (smart_buf == NULL) {
        cam_freeccb(ccb);
        cam_close_device(cam_dev);
        return -4; /* Memory allocation failure */
    }

    /* --- PROTOCOL BRANCH 1: USB / SCSI Direct Access Devices (da) --- */
    if (strncmp(base_disk, "da", 2) == 0) {
        memset(&ccb->csio, 0, sizeof(struct ccb_scsiio));

        cam_fill_csio(&ccb->csio, 2, NULL, CAM_DIR_IN, CAM_TAG_ACTION_NONE,
                      (uint8_t *)smart_buf, sizeof(struct smart_values), SSD_FULL_SIZE, 16, 5000);

        uint8_t *cdb = ccb->csio.cdb_io.cdb_bytes;

        /* Strict T10 SAT-compliant 16-byte ATA PASS-THROUGH mapping */
        cdb[0]  = 0x85;       /* Opcode: ATA PASS-THROUGH (16) */
        cdb[1]  = (4 << 1);   /* Protocol: PIO Data-In */
        cdb[2]  = 0x2E;       /* T_DIR=1 (In), BYTE_BLOCK=0 (Bytes), T_LENGTH=2 (Sector Count) */
        cdb[3]  = 0x00;       /* Features (HO) */
        cdb[4]  = 0xD0;       /* Features (LO): SMART READ DATA subcommand */
        cdb[5]  = 0x00;       /* Sector Count (HO) */
        cdb[6]  = 0x01;       /* Sector Count (LO): Read 1 sector */
        cdb[7]  = 0x00;       /* LBA Low (HO) */
        cdb[8]  = 0x00;       /* LBA Low (LO) */
        cdb[9]  = 0x00;       /* LBA Mid (HO) */
        cdb[10] = 0x4F;       /* LBA Mid (LO): SMART Magic Signature */
        cdb[11] = 0x00;       /* LBA High (HO) */
        cdb[12] = 0xC2;       /* LBA High (LO): SMART Magic Signature */
        cdb[13] = 0x00;       /* Device */
        cdb[14] = 0xB0;       /* ATA Command Opcode: SMART Command */
        cdb[15] = 0x00;       /* Control */

        if (cam_send_ccb(cam_dev, ccb) == 0) {
            uint32_t cam_status = ccb->ccb_h.status & CAM_STATUS_MASK;
            /*
             * Accept standard completion (CAM_REQ_CMP) or T10 SAT-compliant
             * auto-sense descriptors (CAM_SCSI_STATUS_ERROR with CHECK CONDITION).
             */
            if (cam_status == CAM_REQ_CMP || cam_status == CAM_SCSI_STATUS_ERROR) {
                data_fetched = true;
            }
        }
    }
    /* --- PROTOCOL BRANCH 2: Native SATA/ATA Devices (ada) --- */
    else if (strncmp(base_disk, "ada", 3) == 0) {
        memset(&ccb->ataio, 0, sizeof(struct ccb_ataio));
        ccb->ccb_h.func_code = XPT_ATA_IO; 
        ccb->ccb_h.flags = CAM_DIR_IN; 
        ccb->ccb_h.timeout = 5000;
        
        ccb->ataio.data_ptr = (uint8_t *)smart_buf; 
        ccb->ataio.dxfer_len = sizeof(struct smart_values);
        
        ccb->ataio.cmd.command = 0xB0;  /* SMART Command Opcode */
        ccb->ataio.cmd.features = 0xD0; /* READ DATA Subcommand */
        ccb->ataio.cmd.lba_mid = 0x4F;  /* SMART Magic Signature */
        ccb->ataio.cmd.lba_high = 0xC2; /* SMART Magic Signature */

        if (cam_send_ccb(cam_dev, ccb) == 0 && (ccb->ccb_h.status & CAM_STATUS_MASK) == CAM_REQ_CMP) {
            data_fetched = true;
        }
    }

    int match_count = 0;

    /* Step 2: Unpack buffer matrix if execution on transport layer succeeded */
    if (data_fetched) {
        for (int i = 0; i < 30; i++) {
            struct smart_attribute *src = &smart_buf->attr[i];
            
            /* Attribute ID 0x00 marks an unpopulated trailing entry slot */
            if (src->id == 0) {
                continue;
            }

            if (match_count < max_counters) {
                counters_out[match_count].id = src->id;
                counters_out[match_count].value = src->current;
                counters_out[match_count].worst = src->worst;

                /* Unpack 48-bit Raw data from standard low-to-high byte order registers */
                uint64_t raw = 0;
                for (int b = 0; b < 6; b++) {
                    raw |= ((uint64_t)src->raw[b]) << (b * 8);
                }
                counters_out[match_count].raw_val = raw;
                match_count++;
            }
        }
    }

    /* Step 3: Clear runtime allocations and descriptors safely */
    free(smart_buf);
    cam_freeccb(ccb);
    cam_close_device(cam_dev);

    if (!data_fetched) {
        return -5; /* ATA/SAT transport execution failure */
    }

    return match_count; /* Return absolute count of valid packed structs */
}


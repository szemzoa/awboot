#include "common.h"
#include "loaders.h"
#include "board.h"
#if CONFIG_BOOT_SPINAND
#include "fdt.h"
#endif

#if CONFIG_BOOT_SDCARD || CONFIG_BOOT_MMC

#include "sdmmc.h"

FATFS fs;

#ifndef CLTBL_DWORDS
#define CLTBL_DWORDS 2000U
#endif

/*
 * Read a file straight into SDRAM, one DMA transfer per run of contiguous
 * clusters. Reading through FatFs copies the data twice, which is slower than
 * the card itself because the data cache is off. The last sector is read whole,
 * so up to 511 bytes after the end of the file are overwritten.
 */
static FRESULT read_direct(const char *path, uint8_t *dest, u32 *size)
{
	static DWORD cltbl[CLTBL_DWORDS];
	FIL			 file;

	FRESULT fret = f_open(&file, path, FA_READ);
	if (fret != FR_OK)
		return fret;

	cltbl[0]   = CLTBL_DWORDS;
	file.cltbl = cltbl;
	fret	   = f_lseek(&file, CREATE_LINKMAP);

	const FATFS *vol = file.obj.fs;
	*size			 = (u32)f_size(&file);
	u32 sectors		 = (*size + FF_MIN_SS - 1U) / FF_MIN_SS;

	// Link map: {number of clusters, first cluster} pairs, ended by a zero
	for (const DWORD *run = &cltbl[1]; (fret == FR_OK) && (sectors > 0U); run += 2) {
		if (run[0] == 0U) {
			fret = FR_INT_ERR;
			break;
		}

		const LBA_t lba	  = vol->database + (LBA_t)vol->csize * (run[1] - 2U);
		const u32	count = min(sectors, (u32)(run[0] * vol->csize));

		if (sdmmc_blk_read(&card0, dest, lba, count) != count)
			fret = FR_DISK_ERR;
		dest += count * FF_MIN_SS;
		sectors -= count;
	}

	f_close(&file);
	return fret;
}

void sdmmc_speed_test(void)
{
	u32 start = time_ms();
	u32 test_time;
	u32 kb_tested;
	u32 kb_per_second;

	sdmmc_blk_read(&card0, (u8 *)(SDRAM_BASE), 0, CONFIG_SDMMC_SPEED_TEST_SIZE);
	test_time	  = time_ms() - start;
	kb_tested	  = (CONFIG_SDMMC_SPEED_TEST_SIZE * 512U) / 1024U;
	kb_per_second = (test_time == 0U) ? 0U : (CONFIG_SDMMC_SPEED_TEST_SIZE * 512U) / test_time;
	if (kb_per_second < 1000) {
		info("SDMMC: speedtest %" PRIu32 "KB in %" PRIu32 "ms at %" PRIu32 "KB/S\r\n", kb_tested, test_time,
			 kb_per_second);
	} else {
		u32 mb_per_second = kb_per_second / 1024;
		info("SDMMC: speedtest %" PRIu32 "KB in %" PRIu32 "ms at %" PRIu32 "MB/S\r\n", kb_tested, test_time,
			 mb_per_second);
	}
}

int mount_sdmmc()
{
	FRESULT fret;

	/* mount fs */
	fret = f_mount(&fs, "", 1);
	if (fret != FR_OK) {
		error("FATFS: mount error: %d\r\n", fret);
		return -1;
	} else {
		debug("FATFS: mount OK\r\n");
	}

	return 0;
}

void unmount_sdmmc(void)
{
	FRESULT fret;

	/* umount fs */
	fret = f_mount(0, "", 0);
	if (fret != FR_OK) {
		error("FATFS: unmount error %d\r\n", fret);
	} else {
		debug("FATFS: unmount OK\r\n");
	}
}

int read_file(const char *filename, uint8_t *dest)
{
	if (!filename) {
		error("FATFS: empty filename\r\n");
		return -1;
	}
	if (!dest) {
		error("FATFS: empty destination\r\n");
		return -1;
	}

#if LOG_LEVEL >= LOG_DEBUG
	u32 start = time_ms();
#endif

	u32		total_bytes = 0U;
	FRESULT fret		= read_direct(filename, dest, &total_bytes);
	if (fret != FR_OK) {
		error("FATFS: file read: [%s]: error %d\r\n", filename, fret);
		return -1;
	}

#if LOG_LEVEL >= LOG_DEBUG
	u32 duration   = time_ms() - start + 1U;
	f32 throughput = ((f32)total_bytes / (f32)duration) / 1024.0f;
	debug("FATFS: %s read in %" PRIu32 "ms at %.2fMB/S\r\n", filename, duration, throughput);
#endif

	return (int)total_bytes;
}

int load_sdmmc(image_info_t *image)
{
	int ret;

#if LOG_LEVEL >= LOG_DEBUG
	u32 start;
	start = time_ms();
#endif // LOG_LEVEL >= LOG_DEBUG

	info("FATFS: read %s addr=%x\r\n", image->of_filename, (unsigned int)image->dtb_dest);
	ret = read_file(image->of_filename, image->dtb_dest);
	if (ret <= 0)
		return ret;
	image->kernel_size = ret;

	info("FATFS: read %s addr=%x\r\n", image->filename, (unsigned int)image->kernel_dest);
	ret = read_file(image->filename, image->kernel_dest);
	if (ret <= 0)
		return ret;
	image->dtb_size = ret;

	if (image->initrd_filename && image->initrd_dest) {
		if (strlen(image->initrd_filename)) {
			info("FATFS: read %s addr=%x\r\n", image->initrd_filename, (unsigned int)image->initrd_dest);
			ret = read_file(image->initrd_filename, image->initrd_dest);
			if (ret <= 0)
				return ret;
			image->initrd_size = ret;
		}
	}

#if LOG_LEVEL >= LOG_DEBUG
	debug("FATFS: done in %" PRIu32 "ms\r\n", time_ms() - start);
#endif

	return 0;
}
#endif

#if CONFIG_BOOT_SPINAND
int load_spi_nand(sunxi_spi_t *spi, image_info_t *image)
{
	linux_zimage_header_t *hdr;
	unsigned int		   size;
	uint64_t			   start, time;

	if (spi_nand_detect(spi) != 0)
		return -1;

	/* get dtb size and read */
	spi_nand_read(spi, image->dtb_dest, CONFIG_SPINAND_DTB_ADDR, (uint32_t)sizeof(boot_param_header_t));
	if (fdt_check_blob_valid(image->dtb_dest) != 0) {
		error("SPI-NAND: DTB verification failed\r\n");
		return -1;
	}

	size = fdt_get_total_size(image->dtb_dest);
	debug("SPI-NAND: dt blob: Copy from 0x%08x to 0x%08lx size:0x%08x\r\n", CONFIG_SPINAND_DTB_ADDR,
		  (uint32_t)image->dtb_dest, size);
	start = time_us();
	spi_nand_read(spi, image->dtb_dest, CONFIG_SPINAND_DTB_ADDR, (uint32_t)size);
	time = time_us() - start;
	info("SPI-NAND: read dt blob of size %u at %.2fMB/S\r\n", size, (f32)(size / time));

	/* get kernel size and read */
	spi_nand_read(spi, image->kernel_dest, CONFIG_SPINAND_KERNEL_ADDR, (uint32_t)sizeof(linux_zimage_header_t));
	hdr = (linux_zimage_header_t *)image->kernel_dest;
	if (hdr->magic != LINUX_ZIMAGE_MAGIC) {
		debug("SPI-NAND: zImage verification failed\r\n");
		return -1;
	}
	size = hdr->end - hdr->start;
	debug("SPI-NAND: Image: Copy from 0x%08x to 0x%08lx size:0x%08x\r\n", CONFIG_SPINAND_KERNEL_ADDR,
		  (uint32_t)image->kernel_dest, size);
	start = time_us();
	spi_nand_read(spi, image->kernel_dest, CONFIG_SPINAND_KERNEL_ADDR, (uint32_t)size);
	time = time_us() - start;
	info("SPI-NAND: read Image of size %u at %.2fMB/S\r\n", size, (f32)(size / time));

	return 0;
}
#endif

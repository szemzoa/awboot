/*-----------------------------------------------------------------------*/
/* Low level disk I/O module SKELETON for FatFs     (C)ChaN, 2019        */
/*-----------------------------------------------------------------------*/
/* If a working storage control module is available, it should be        */
/* attached to the FatFs via a glue function rather than modifying it.   */
/* This is an example of glue functions to attach various exsisting      */
/* storage control modules to the FatFs module with a defined API.       */
/*-----------------------------------------------------------------------*/
#include "ff.h" /* Obtains integer types */
#include "diskio.h"
#include "common.h"
#include "sdmmc.h"
#include "debug.h"
#include "dram.h"
#include "sunxi_dma.h"
#include "board.h"

static DSTATUS Stat = STA_NOINIT; /* Disk status */
#ifdef CONFIG_FATFS_CACHE_SIZE
static u8 *const cache		= (u8 *)SDRAM_BASE;
static const u32 cache_size = (CONFIG_FATFS_CACHE_SIZE);
static u32		 cache_first, cache_last;
#endif

/*-----------------------------------------------------------------------*/
/* Get Drive Status                                                      */
/*-----------------------------------------------------------------------*/

DSTATUS disk_status(BYTE pdrv /* Physical drive nmuber to identify the drive */
)
{
	if (pdrv)
		return STA_NOINIT;

#ifdef CONFIG_FATFS_CACHE_SIZE
	cache_first = 0xFFFFFFFF - cache_size; // Set to a big sector for a proper init
	cache_last	= 0xFFFFFFFF;
#endif

	return Stat;
}

/*-----------------------------------------------------------------------*/
/* Inidialize a Drive                                                    */
/*-----------------------------------------------------------------------*/

DSTATUS disk_initialize(BYTE pdrv /* Physical drive nmuber to identify the drive */
)
{
	if (pdrv)
		return STA_NOINIT;

	Stat &= ~STA_NOINIT;

	return Stat;
}

/*-----------------------------------------------------------------------*/
/* Read Sector(s)                                                        */
/*-----------------------------------------------------------------------*/

DRESULT disk_read(BYTE	pdrv, /* Physical drive nmuber to identify the drive */
				  BYTE *buff, /* Data buffer to store read data */
				  LBA_t sector, /* Start sector in LBA */
				  UINT	count /* Number of sectors to read */
)
{
	if (pdrv || !count)
		return RES_PARERR;
	if (Stat & STA_NOINIT)
		return RES_NOTRDY;

	trace("FATFS: read %" PRIu32 " sectors at %" PRIu32 "\r\n", (uint32_t)count, (uint32_t)sector);

#ifdef CONFIG_FATFS_CACHE_SIZE
	u32 first = sector;
	u32 left  = count;

	// A read may start in the cached window and end after it, so it is served
	// window by window. Each pass copies only what the window holds: copying
	// the whole request after a refill writes past the caller's buffer.
	while (left > 0U) {
		if (first < cache_first || first >= cache_last) {
			const u32 read_pos = (first / cache_size) * cache_size; // TODO: check with card max capacity
			const u32 blkread  = sdmmc_blk_read(&card0, cache, read_pos, cache_size);

			if (blkread != cache_size) {
				// Nothing valid is cached any more
				cache_first = 0xFFFFFFFF - cache_size;
				cache_last	= 0xFFFFFFFF;
				warning("FATFS: MMC read %" PRIu32 "/%" PRIu32 " blocks\r\n", blkread, cache_size);
				return RES_ERROR;
			}
			cache_first = read_pos;
			cache_last	= read_pos + cache_size;
			trace("FATFS: cached %" PRIu32 " sectors at [%" PRIu32 "-%" PRIu32 "]\r\n", blkread, cache_first,
				  cache_last);
		}

		u32 n = cache_last - first;
		if (n > left) {
			n = left;
		}
		memcpy(buff, cache + ((first - cache_first) * FF_MIN_SS), n * FF_MIN_SS);
		buff += n * FF_MIN_SS;
		first += n;
		left -= n;
	}

	return RES_OK;
#else
	return (sdmmc_blk_read(&card0, buff, sector, count) == count ? RES_OK : RES_ERROR);
#endif
}

/*-----------------------------------------------------------------------*/
/* Write Sector(s)                                                       */
/*-----------------------------------------------------------------------*/

#if FF_FS_READONLY == 0

DRESULT disk_write(BYTE		   pdrv, /* Physical drive nmuber to identify the drive */
				   const BYTE *buff, /* Data to be written */
				   LBA_t	   sector, /* Start sector in LBA */
				   UINT		   count /* Number of sectors to write */
)
{
	return RES_ERROR;
}

#endif

/*-----------------------------------------------------------------------*/
/* Miscellaneous Functions                                               */
/*-----------------------------------------------------------------------*/

DRESULT disk_ioctl(BYTE	 pdrv, /* Physical drive nmuber (0..) */
				   BYTE	 cmd, /* Control code */
				   void *buff /* Buffer to send/receive control data */
)
{
	return RES_PARERR;
}

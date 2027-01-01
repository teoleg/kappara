/*
 * ios/app/FileView.h -- one file and its blocks, in memory and on the disk, as a drawing
 *
 * Nothing here knows a name.  What is drawn is what kappara printed in /proc/buf, /proc/extents and /proc/layers at one
 * moment, put together by status_snap().
 */
#import <UIKit/UIKit.h>

#include "status.h"

/* From top to bottom: VFS with the file's name; the file system with the three things that it has on the disk for a file;
 * the buffers; the driver; and the disk.  1 is the directory that has the file's name, 2 its inode, 3 its data.  The
 * yellow number in the box of one leads to the next.  An arrow down is yellow when a block of it is in memory.
 *
 * One square is one block, in the buffers and on the disk, and its colour says what that is for.  On the disk it is bright
 * when it is in a buffer too.  The squares of 1, 2 and 3 have a yellow edge and the number.  Under the drawing stands a
 * sentence for each of them, and after a tap on a square without a file what that one is.
 *
 * Nothing moves here.  It is as high as this file needs. */
@interface FileView : UIView
@property (nonatomic, copy) void (^picks)(int file);		/* somebody tapped on a square of this file */
- (void)show:(const struct status_snap *)s file:(int)file;	/* it has to stay where it is; NULL: nothing */
@end

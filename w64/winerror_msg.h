/* winerror_msg.h - Win32 error code to English text.

   One table for both FormatMessage implementations: w64/k32.c (the 64-bit
   runtime) and runtime/sys_more.c (the 32-bit runtime).

   Wording starts from Mono's MIT-licensed Win32Exception table
   (mcs/class/System/ReferenceSources/Win32Exception.cs, Mono project,
   MIT per Mono's LICENSE). The codes an app commonly shows use
   Microsoft's exact system message text (the short factual phrases in
   winerror.h / the system message table); that is the whole extent of
   the Microsoft text copied here, not the catalog.

   winerror_text() normalizes HRESULT_FROM_WIN32(x) (0x8007xxxx) to x,
   which is what FormatMessage does on Windows. A code that is not in
   the table returns NULL, so FormatMessage fails with
   ERROR_MR_MID_NOT_FOUND (317) as it does on Windows, and callers fall
   back to their own hex formatting. */
#ifndef DAISY_WINERROR_MSG_H
#define DAISY_WINERROR_MSG_H

#include <stdint.h>
#include <stddef.h>

static const struct { uint32_t code; const char *text; } g_winerror_msgs[] = {
    {0, "The operation completed successfully."},
    {1, "Incorrect function."},
    {2, "The system cannot find the file specified."},
    {3, "The system cannot find the path specified."},
    {4, "The system cannot open the file."},
    {5, "Access is denied."},
    {6, "The handle is invalid."},
    {8, "Not enough memory resources are available to process this command."},
    {11, "An attempt was made to load a program with an incorrect format."},
    {12, "The access code is invalid."},
    {13, "The data is invalid."},
    {14, "Not enough memory resources are available to complete this operation."},
    {15, "The system cannot find the drive specified."},
    {17, "The system cannot move the file to a different disk drive."},
    {18, "There are no more files."},
    {19, "The media is write protected."},
    {21, "The device is not ready."},
    {23, "Data error (cyclic redundancy check)."},
    {24, "The program issued a command but the command length is incorrect."},
    {25, "The drive cannot locate a specific area or track on the disk."},
    {27, "The drive cannot find the sector requested."},
    {28, "The printer is out of paper."},
    {29, "The system cannot write to the specified device."},
    {30, "The system cannot read from the specified device."},
    {31, "A device attached to the system is not functioning."},
    {32, "The process cannot access the file because it is being used by another process."},
    {33, "The process cannot access the file because another process has locked a portion of the file."},
    {36, "Too many files opened for sharing."},
    {38, "Reached the end of the file."},
    {39, "The disk is full."},
    {50, "The request is not supported."},
    {55, "Device does not exist"},
    {57, "ADAP HDW error"},
    {58, "Bad net response"},
    {59, "Unexpected net error"},
    {64, "Netname deleted"},
    {65, "Network access denied"},
    {67, "Bad net name"},
    {68, "Too many names"},
    {80, "The file exists."},
    {82, "Cannot make"},
    {83, "Fail i24"},
    {85, "Already assigned"},
    {86, "Invalid password"},
    {87, "The parameter is incorrect."},
    {88, "Net write fault"},
    {100, "Too many semaphores"},
    {101, "Exclusive semaphore already owned"},
    {102, "Semaphore is set"},
    {103, "Too many semaphore requests"},
    {104, "Invalid at interrupt time"},
    {105, "Semaphore owner died"},
    {106, "Semaphore user limit"},
    {107, "Disk change"},
    {108, "Drive locked"},
    {109, "The pipe has been ended."},
    {110, "Open failed"},
    {111, "Buffer overflow"},
    {112, "Disk full"},
    {113, "No more search handles"},
    {114, "Invalid target handle"},
    {117, "Invalid category"},
    {118, "Invalid verify switch"},
    {119, "Bad driver level"},
    {120, "This function is not supported on this system."},
    {122, "The data area passed to a system call is too small."},
    {123, "The filename, directory name, or volume label syntax is incorrect."},
    {124, "Invalid level"},
    {125, "No volume label"},
    {126, "The specified module could not be found."},
    {127, "The specified procedure could not be found."},
    {128, "Wait no children"},
    {129, "Child not complete"},
    {130, "Direct access handle"},
    {131, "An attempt was made to move the file pointer before the beginning of the file."},
    {132, "Seek on device"},
    {145, "The directory is not empty."},
    {183, "Cannot create a file when that file already exists."},
    {193, "%1 is not a valid Win32 application."},
    {203, "The system could not find the environment option that was entered."},
    {206, "The filename or extension is too long."},
    {231, "All pipe instances are busy."},
    {234, "More data is available."},
    {259, "No more data is available."},
    {267, "The directory name is invalid."},
    {288, "Attempt to release mutex not owned by caller."},
    {298, "Too many posts were made to a semaphore."},
    {487, "Attempt to access invalid address."},
    {536, "Waiting for a process to open the other end of the pipe."},
    {995, "The I/O operation has been aborted because of either a thread exit or an application request."},
    {996, "Overlapped I/O event is not in a signaled state."},
    {997, "Overlapped I/O operation is in progress."},
    {1006, "The volume for a file has been externally altered so that the opened file is no longer valid."},
    {1008, "An attempt was made to reference a token that does not exist."},
    {1132, "Mapped alignment"},
    {1150, "The specified program requires a newer version of Windows."},
    {1168, "Element not found."},
    {1314, "A required privilege is not held by the client."},
    {1332, "No mapping between account names and security IDs was done."},
    {1338, "The security descriptor structure is invalid."},
    {1400, "Invalid window handle."},
    {1407, "Cannot find window class."},
    {1460, "This operation returned because the timeout period expired."},
    {1801, "The printer name is invalid."},
    {1813, "The specified resource type cannot be found in the image file."},
    {1814, "The specified resource name cannot be found in the image file."},
    {10045, "Operation not supported"},
    {10047, "An address incompatible with the requested protocol was used"},
    {10055, "Not enough buffer space is available"},
    {11001, "No such host is known"},
};

static const char *winerror_text(uint32_t code)
{
    if ((code & 0xffff0000u) == 0x80070000u) code &= 0xffffu;   /* HRESULT_FROM_WIN32 */
    size_t lo = 0, hi = sizeof g_winerror_msgs / sizeof *g_winerror_msgs;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (g_winerror_msgs[mid].code < code) lo = mid + 1;
        else hi = mid;
    }
    if (lo < sizeof g_winerror_msgs / sizeof *g_winerror_msgs && g_winerror_msgs[lo].code == code)
        return g_winerror_msgs[lo].text;
    return 0;
}

#endif

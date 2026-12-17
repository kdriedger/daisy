/* A minimal VLC "dialogs provider" so skins2 can start without the Qt interface.
 * It answers the generic file open/save requests with the Win32 common dialogs
 * and ignores everything else (no popup menus, no preferences). */
#include <winsock2.h>
#include <windows.h>
#include <commdlg.h>

/* vlc_threads.h expects poll() from a POSIX-ish layer; nothing here calls it. */
int poll(struct pollfd *, unsigned, int);

#include <vlc_common.h>
#include <vlc_plugin.h>
#include <vlc_interface.h>
#include <stdio.h>

static void show_dialog( intf_thread_t *p_intf, int i_event, int i_arg,
                         intf_dialog_args_t *p_arg )
{
    (void) p_intf; (void) i_arg;
    if( i_event != INTF_DIALOG_FILE_GENERIC || !p_arg )
        return;

    /* VLC's extension string is "Name|*.ext;*.ext2|Other|*"; the common dialog
     * wants "Name\0*.ext;*.ext2\0Other\0*\0\0". */
    const char *ext = p_arg->psz_extensions ? p_arg->psz_extensions : "";
    size_t n = strlen( ext );
    char *filter = malloc( n + 3 );
    if( !filter ) return;
    memcpy( filter, ext, n );
    for( size_t i = 0; i < n; i++ )
        if( filter[i] == '|' ) filter[i] = '\0';
    filter[n] = '\0'; filter[n+1] = '\0';

    char file[1024] = "";
    OPENFILENAMEA ofn;
    memset( &ofn, 0, sizeof ofn );
    ofn.lStructSize = sizeof ofn;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = sizeof file;
    ofn.lpstrTitle = "VLC";
    ofn.Flags = p_arg->b_save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST;

    int ok = p_arg->b_save ? GetSaveFileNameA( &ofn ) : GetOpenFileNameA( &ofn );

    if( ok ) {
        p_arg->i_results = 1;
        p_arg->psz_results = calloc( 1, sizeof(char *) );
        if( p_arg->psz_results ) {
            if( p_arg->b_save ) {
                p_arg->psz_results[0] = strdup( file );
            } else {
                /* open results are URIs in VLC */
                size_t len = strlen( file );
                char *uri = malloc( len + 10 );
                if( uri ) {
                    size_t k = 0;
                    memcpy( uri, "file:///", 8 ); k = 8;
                    for( size_t i = 0; i < len; i++ )
                        uri[k++] = file[i] == '\\' ? '/' : file[i];
                    uri[k] = '\0';
                    p_arg->psz_results[0] = uri;
                }
            }
        }
    } else {
        p_arg->i_results = 0;
    }

    if( p_arg->pf_callback ) p_arg->pf_callback( p_arg );
    if( p_arg->psz_results ) {
        for( int i = 0; i < p_arg->i_results; i++ ) free( p_arg->psz_results[i] );
        free( p_arg->psz_results );
    }
    free( p_arg->psz_title );
    free( p_arg->psz_extensions );
    free( p_arg );
    free( filter );
}

static int Open( vlc_object_t *p_this )
{
    intf_thread_t *p_intf = (intf_thread_t *)p_this;
    p_intf->pf_show_dialog = show_dialog;
    return VLC_SUCCESS;
}

static void Close( vlc_object_t *p_this )
{
    (void) p_this;
}

vlc_module_begin()
    set_description( "Dialogs provider stub" )
    set_capability( "dialogs provider", 1 )
    set_callbacks( Open, Close )
vlc_module_end()

__declspec(dllexport) int __stdcall DllMain( void *h, uint32_t why, void *p )
{
    (void) h; (void) why; (void) p;
    return 1;
}

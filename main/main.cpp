#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vmchset.h"
#include "vmeditor.h"
#include "vmgraph.h"
#include "vmio.h"
#include "vmstdlib.h"
#include "vmsys.h"

#define MAX_ITEMS       128
#define MAX_ITEM_CHARS  96
#define MAX_FILE_BYTES  32768
#define EDIT_BYTES      (MAX_ITEM_CHARS * sizeof(VMWCHAR))

typedef enum {
    UI_BROWSER,
    UI_MENU,
    UI_DELETE_CONFIRM
} UiMode;

typedef enum {
    EDIT_NONE,
    EDIT_NEW,
    EDIT_RENAME
} EditMode;

typedef struct {
    VMWCHAR name[MAX_ITEM_CHARS];
    VMBOOL checked;
} CheckItem;

static CheckItem g_items[MAX_ITEMS];

static VMINT g_count = 0;
static VMINT g_selected = 0;
static VMINT g_scroll = 0;
static VMINT g_visible_rows = 1;

static VMINT g_layer = -1;
static VMINT g_screen_w = 0;
static VMINT g_screen_h = 0;
static VMINT g_font_h = 14;
static VMINT g_header_h = 24;
static VMINT g_footer_h = 24;
static VMINT g_softkey_h = 24;

static UiMode g_ui = UI_BROWSER;
static EditMode g_edit_mode = EDIT_NONE;

static VMINT g_menu_selected = 0;

//static VMWCHAR g_folder[64];
//static VMWCHAR g_file_path[128];
static VMWCHAR g_folder[260];
static VMWCHAR g_file_path[260];

static VMINT32 g_editor = 0;
static VMWCHAR* g_editor_buffer = NULL;
static VMBOOL g_editor_suspended = VM_FALSE;

static VMWCHAR g_label_save[16];
static VMWCHAR g_label_ok[16];
static VMWCHAR g_label_back[16];

static VMWCHAR g_status[96];

static vm_editor_font_attribute g_editor_font =
    {0, 0, 0, 20};

static vm_input_mode_enum g_input_modes[] = {
    VM_INPUT_MODE_MULTITAP_FIRST_UPPERCASE_ABC,
    VM_INPUT_MODE_123,
    VM_INPUT_MODE_123_SYMBOLS,
    VM_INPUT_MODE_NONE
};

/* Forward declarations */

static void render_screen(void);
static void update_scroll(void);
static VMINT save_checklist(void);
static VMINT load_checklist(void);

static void start_item_editor(EditMode mode);
static void finish_item_editor(VMBOOL save);

static void editor_save_cb(void);
static void editor_back_cb(void);

static void handle_key(VMINT event, VMINT keycode);
static void handle_sysevt(VMINT message, VMINT param);


/* --------------------------------------------------
   String helpers
   -------------------------------------------------- */

static void ascii_to_wide(
    VMWSTR dst,
    VMINT bytes,
    const char* src)
{
    vm_ascii_to_ucs2(
        dst,
        bytes,
        (VMSTR)(src ? src : "")
    );
}

static vm_graphic_color rgb(
    VMUINT8 r,
    VMUINT8 g,
    VMUINT8 b)
{
    vm_graphic_color c;

    c.vm_color_565 =
        VM_COLOR_888_TO_565(r, g, b);

    c.vm_color_888 =
        ((VMUINT32)b << 16) |
        ((VMUINT32)g << 8) |
        r;

    return c;
}

static void set_status(const char* text)
{
    ascii_to_wide(
        g_status,
        sizeof(g_status),
        text
    );
}


/* --------------------------------------------------
   File paths
   -------------------------------------------------- */

//static void create_default_path(void)
//{
//    VMINT drv;
//    VMCHAR path[128];

//    drv = vm_get_removable_driver();

//    if (drv < 0)
//        drv = vm_get_system_driver();

//    sprintf(path, "%c:\\Checklist", drv);
//    ascii_to_wide(g_folder, sizeof(g_folder), path);
//    sprintf(path, "%c:\\Checklist\\checklist.txt", drv);
//    ascii_to_wide(g_file_path, sizeof(g_file_path), path);
//}

static void create_default_path(void)
{
    VMWCHAR fullPath[260] = {0};
    VMWCHAR extension[8] = {0};
    VMINT len;

    vm_get_exec_filename(fullPath);
    len = vm_wstrlen(fullPath);

    if (len < 4)
        return;

    ascii_to_wide(extension, sizeof(extension), "txt");
    vm_wstrncpy(g_file_path, fullPath, len - 3);
    g_file_path[len - 3] = 0;
    vm_wstrcat(g_file_path, extension);
}

/* --------------------------------------------------
   UTF-8 conversion
   -------------------------------------------------- */

static VMINT wide_to_utf8(
    VMWSTR src,
    char* dst,
    VMINT dst_bytes)
{
    VMINT rc;

    if (!src || !dst || dst_bytes <= 0)
        return -1;

    memset(dst, 0, dst_bytes);

    if (vm_wstrlen(src) == 0)
        return 0;

    rc = vm_chset_convert(
        VM_CHSET_UCS2,
        VM_CHSET_UTF8,
        (VMCHAR*)src,
        dst,
        dst_bytes
    );

    if (rc != VM_CHSET_CONVERT_SUCCESS)
        return -1;

    dst[dst_bytes - 1] = 0;

    return strlen(dst);
}

static VMINT utf8_to_wide(
    const char* src,
    VMWSTR dst,
    VMINT dst_bytes)
{
    VMINT rc;

    if (!src || !dst || dst_bytes <= 0)
        return -1;

    memset(dst, 0, dst_bytes);

    if (!*src)
        return 0;

    rc = vm_chset_convert(
        VM_CHSET_UTF8,
        VM_CHSET_UCS2,
        (VMCHAR*)src,
        (VMCHAR*)dst,
        dst_bytes
    );

    if (rc != VM_CHSET_CONVERT_SUCCESS)
        return -1;

    dst[(dst_bytes / sizeof(VMWCHAR)) - 1] = 0;

    return vm_wstrlen(dst);
}


/* --------------------------------------------------
   Save checklist
   -------------------------------------------------- */

static VMINT save_checklist(void)
{
    VMFILE file;
    VMUINT written;
    VMINT i;

    char utf8[MAX_ITEM_CHARS * 3 + 8];

    file = vm_file_open(
        g_file_path,
        MODE_CREATE_ALWAYS_WRITE,
        VM_FALSE
    );

    if (file < 0)
        return -1;

    for (i = 0; i < g_count; i++) {

        char prefix[3];

        VMINT len;

        prefix[0] = g_items[i].checked ? '1' : '0';

        prefix[1] = '|';
        prefix[2] = 0;

        written = 0;

        if (vm_file_write(
                file,
                prefix,
                2,
                &written) < 0 ||
            written != 2)
        {
            vm_file_close(file);
            return -2;
        }

        len = wide_to_utf8(
            g_items[i].name,
            utf8,
            sizeof(utf8)
        );

        if (len < 0) {
            vm_file_close(file);
            return -3;
        }

        if (len > 0) {

            written = 0;

            if (vm_file_write(
                    file,
                    utf8,
                    len,
                    &written) < 0 ||
                written != (VMUINT)len)
            {
                vm_file_close(file);
                return -4;
            }
        }

        written = 0;

        if (vm_file_write(
                file,
                (void*)"\r\n",
                2,
                &written) < 0 ||
            written != 2)
        {
            vm_file_close(file);
            return -5;
        }
    }

    vm_file_close(file);

    return 0;
}


/* --------------------------------------------------
   Load checklist
   -------------------------------------------------- */

static VMINT load_checklist(void)
{
    VMFILE file;

    VMUINT size = 0;
    VMUINT nread = 0;

    char* data;
    char* line;

    g_count = 0;
    g_selected = 0;
    g_scroll = 0;

    file = vm_file_open(
        g_file_path,
        MODE_READ,
        VM_FALSE
    );

    if (file < 0)
        return -1;

    if (vm_file_getfilesize(
            file,
            &size) != 0 ||
        size > MAX_FILE_BYTES)
    {
        vm_file_close(file);
        return -2;
    }

    data = (char*)vm_malloc(size + 1);

    if (!data) {
        vm_file_close(file);
        return -3;
    }

    if (size > 0) {

        if (vm_file_read(
                file,
                data,
                size,
                &nread) < 0 ||
            nread != size)
        {
            vm_free(data);
            vm_file_close(file);
            return -4;
        }
    }

    vm_file_close(file);

    data[nread] = 0;

    line = data;

    /* Skip UTF-8 BOM */

    if (nread >= 3 &&
        (unsigned char)line[0] == 0xEF &&
        (unsigned char)line[1] == 0xBB &&
        (unsigned char)line[2] == 0xBF)
    {
        line += 3;
    }

    while (*line && g_count < MAX_ITEMS) {

        char* next = strchr(line, '\n');

        if (next)
            *next++ = 0;

        VMINT len = strlen(line);

        while (len > 0 &&
               (line[len - 1] == '\r' ||
                line[len - 1] == '\n'))
        {
            line[--len] = 0;
        }

        if (len >= 2 &&
            (line[0] == '0' || line[0] == '1') &&
            line[1] == '|')
        {
            CheckItem* item = &g_items[g_count];

            item->checked =
                line[0] == '1' ? VM_TRUE : VM_FALSE;

            if (utf8_to_wide(
                    line + 2,
                    item->name,
                    sizeof(item->name)) >= 0)
            {
                if (vm_wstrlen(item->name) > 0)
                    g_count++;
            }
        }

        if (!next)
            break;

        line = next;
    }

    vm_free(data);

    return 0;
}


/* --------------------------------------------------
   Drawing
   -------------------------------------------------- */

static void draw_text(
    VMINT x,
    VMINT y,
    VMWSTR text,
    vm_graphic_color color)
{
    vm_graphic_setcolor(&color);

    vm_graphic_textout_to_layer(
        g_layer,
        x,
        y,
        text,
        vm_wstrlen(text)
    );
}

static void draw_ascii(
    VMINT x,
    VMINT y,
    const char* text,
    vm_graphic_color color)
{
    VMWCHAR wide[128];

    ascii_to_wide(
        wide,
        sizeof(wide),
        text
    );

    draw_text(x, y, wide, color);
}

static void draw_item(VMINT index, VMINT y, VMINT row_h)
{
    vm_graphic_color text = rgb(0, 0, 0);
    vm_graphic_color selected_text = rgb(255, 255, 255);
    vm_graphic_color selected_bg = rgb(122, 91, 84);
    vm_graphic_color green = rgb(0, 130, 0);

    VMBOOL focused = index == g_selected;

    if (focused) {

        vm_graphic_setcolor(&selected_bg);
        vm_graphic_fill_rect_ex(g_layer, 3, y, g_screen_w - 8, row_h);
    }

    /* Checkbox */

//    draw_ascii(5, y + 5, g_items[index].checked ? "[X]" : "[  ]",
//        g_items[index].checked && !focused ? text : (focused ? selected_text : text)
//    );

//    draw_ascii(2, y + 5, g_items[index].checked ? "[X]" : "[  ]",
//        g_items[index].checked && !focused ? text : (focused ? selected_text : text)
//    );

draw_ascii(5, y + 5, "[  ]", focused ? selected_text : text);

//if (g_items[index].checked) {
//    draw_ascii(11, y + 5, "X", focused ? selected_text : text);
//}

if (g_items[index].checked) {
    draw_ascii(11, y + 6, "X", focused ? selected_text : text);
}

    VMWCHAR dots[4];
//    ascii_to_wide(dots, sizeof(dots), "...");
    ascii_to_wide(dots, sizeof(dots), "");

//    vm_graphic_show_truncated_text(g_layer, 39, y + 5, g_screen_w - 46, g_items[index].name,
//        dots, 0, focused ? selected_text.vm_color_565 : text.vm_color_565
//    );

//    vm_graphic_show_truncated_text(g_layer, 39, y + 5, g_screen_w - 7, g_items[index].name,
//        dots, 0, focused ? selected_text.vm_color_565 : text.vm_color_565
//    );

    vm_graphic_show_truncated_text(g_layer, 31, y + 5, g_screen_w - 35, g_items[index].name,
        dots, 0, focused ? selected_text.vm_color_565 : text.vm_color_565
    );

}

static void render_screen(void)
{
    VMINT i;
    VMINT row_h;
    VMINT footer_y;
    VMINT body_h;

    vm_graphic_color bg =
        rgb(255, 255, 153);

    vm_graphic_color header =
        rgb(0, 0, 0);

    vm_graphic_color white =
        rgb(255, 255, 255);

    vm_graphic_color black =
        rgb(0, 0, 0);

    vm_graphic_color popup =
        rgb(34, 39, 50);

    vm_graphic_color selected =
        rgb(122, 91, 84);

    char title[64];

    if (g_layer < 0)
        return;

    vm_graphic_active_layer(g_layer);

    vm_graphic_set_font(VM_SMALL_FONT);

    vm_graphic_setcolor(&bg);

    vm_graphic_fill_rect_ex(
        g_layer,
        0,
        0,
        g_screen_w,
        g_screen_h
    );

    /* Header */

    vm_graphic_setcolor(&header);

    vm_graphic_fill_rect_ex(
        g_layer,
        0,
        0,
        g_screen_w,
        g_header_h
    );

    sprintf(
        title,
        "Checklist (%d/%d)",
        g_count ? g_selected + 1 : 0,
        g_count
    );

    draw_ascii(
        5,
        5,
        title,
        white
    );

    /* Rows */

    footer_y = g_screen_h - g_footer_h;

    row_h = g_font_h + 9;

    body_h = footer_y - g_header_h;

    g_visible_rows =
        body_h > 0 ? body_h / row_h : 1;

    if (g_visible_rows < 1)
        g_visible_rows = 1;

    update_scroll();

    vm_graphic_set_font(VM_MEDIUM_FONT);

    if (g_count == 0) {

        draw_ascii(
            8,
            g_header_h + 12,
            "Checklist empty",
            black
        );

    } else {

        for (i = 0; i < g_visible_rows; i++) {

            VMINT index = g_scroll + i;

            if (index >= g_count)
                break;

            VMINT y =
                g_header_h + i * row_h;

            draw_item(index, y, row_h);
        }
    }

    /* Footer */

    vm_graphic_setcolor(&header);

    vm_graphic_fill_rect_ex(
        g_layer,
        0,
        footer_y,
        g_screen_w,
        g_footer_h
    );

    vm_graphic_set_font(VM_SMALL_FONT);

    draw_ascii(
        3,
        footer_y + 7,
        g_ui == UI_BROWSER ? "Options" : "",
        white
    );

    draw_ascii(
        g_screen_w / 2 - 15,
        footer_y + 7,
        g_ui == UI_BROWSER ? "Check" : "Choose",
        white
    );

//    draw_ascii(g_screen_w - 32, footer_y + 7, g_ui == UI_BROWSER ? "Exit" : "Back", white);
    draw_ascii(g_screen_w - 30, footer_y + 7, g_ui == UI_BROWSER ? "Exit" : "Back", white);

    /* Options menu */

    if (g_ui == UI_MENU) {

        const char* menu[] = {
            "Create new",
            "Rename",
            "Delete"
        };

        VMINT menu_h = 3 * g_softkey_h;
        VMINT menu_y = footer_y - menu_h;
        vm_graphic_setcolor(&popup);
        vm_graphic_fill_rect_ex(g_layer, 0, menu_y, g_screen_w, menu_h);
        vm_graphic_set_font(VM_MEDIUM_FONT);

        for (i = 0; i < 3; i++) {

            VMINT y = menu_y + i * g_softkey_h;

            if (i == g_menu_selected) {
                vm_graphic_setcolor(&selected);
                vm_graphic_fill_rect_ex(g_layer, 0, y, g_screen_w, g_softkey_h);
            }

            draw_ascii(6, y + 5, menu[i], white);
        }
    }

    /* Delete confirmation */

    if (g_ui == UI_DELETE_CONFIRM) {

        VMINT py = g_screen_h / 2 - 25;
        VMINT px = 14; // py = (g_screen_h - ph) / 2;

        vm_graphic_setcolor(&popup);
//        vm_graphic_fill_rect_ex(g_layer, 8, py, g_screen_w - 16, 55);
        vm_graphic_fill_rect_ex(g_layer, 0, g_screen_h - (8 * g_softkey_h), g_screen_w, 7 * g_softkey_h);
        vm_graphic_set_font(VM_MEDIUM_FONT);
//        draw_ascii(15, py + 8, "Delete selected item?", white);
        draw_ascii(px + 5, py + 8, "Delete selected item?", white);
//        draw_ascii(15, py + 30, "OK=Yes  Back=No", white);
    }

    VMINT layer = g_layer;

    vm_graphic_flush_layer(&layer, 1 );
}


/* --------------------------------------------------
   Scrolling
   -------------------------------------------------- */

static void update_scroll(void)
{
    if (g_count == 0) {
        g_selected = 0;
        g_scroll = 0;
        return;
    }

    if (g_selected < 0)
        g_selected = 0;

    if (g_selected >= g_count)
        g_selected = g_count - 1;

    if (g_selected < g_scroll)
        g_scroll = g_selected;

    if (g_selected >=
        g_scroll + g_visible_rows)
    {
        g_scroll =
            g_selected - g_visible_rows + 1;
    }

    if (g_scroll < 0)
        g_scroll = 0;
}


/* --------------------------------------------------
   Check / uncheck
   -------------------------------------------------- */

static void toggle_selected(void)
{
    if (g_count <= 0)
        return;

    g_items[g_selected].checked =
        g_items[g_selected].checked
            ? VM_FALSE
            : VM_TRUE;

    if (save_checklist() != 0)
        set_status("Save failed");

    render_screen();
}


/* --------------------------------------------------
   Delete item
   -------------------------------------------------- */

static void delete_selected(void)
{
    VMINT i;

    if (g_count <= 0)
        return;

    for (i = g_selected; i < g_count - 1; i++) {
        g_items[i] = g_items[i + 1];
    }

    g_count--;

    if (g_selected >= g_count && g_count > 0)
        g_selected = g_count - 1;

    update_scroll();

    if (save_checklist() != 0)
        set_status("Save failed");

    g_ui = UI_BROWSER;

    render_screen();
}


/* --------------------------------------------------
   Editor callbacks
   -------------------------------------------------- */

static VMUINT32 editor_ime_cb(
    VMINT32 handle,
    vm_editor_message_struct_p message)
{
    (void)handle;
    (void)message;

    return 0;
}

static void editor_save_cb(void)
{
    finish_item_editor(VM_TRUE);
}

static void editor_back_cb(void)
{
    finish_item_editor(VM_FALSE);
}


/* --------------------------------------------------
   Open item editor
   -------------------------------------------------- */

static void start_item_editor(EditMode mode)
{
    if (g_editor != 0)
        return;

    if (mode == EDIT_NEW && g_count >= MAX_ITEMS) {
        set_status("Checklist full");
        render_screen();
        return;
    }

    if (mode == EDIT_RENAME && g_count == 0)
        return;

    g_editor_buffer = (VMWCHAR*)vm_malloc(EDIT_BYTES);

    if (!g_editor_buffer) {
        set_status("Not enough memory");
        render_screen();
        return;
    }

    memset(g_editor_buffer, 0, EDIT_BYTES);

    if (mode == EDIT_RENAME) {
        vm_wstrncpy(
            g_editor_buffer,
            g_items[g_selected].name,
            MAX_ITEM_CHARS - 1
        );

        g_editor_buffer[MAX_ITEM_CHARS - 1] = 0;
    }

    g_edit_mode = mode;

    /* Draw checklist before opening editor */
    g_ui = UI_BROWSER;
    render_screen();

    /* Small editor above softkeys */
    VMINT editor_x = 0;
    VMINT editor_y = g_screen_h - (g_softkey_h * 2);
    VMINT editor_w = g_screen_w;
    VMINT editor_h = g_softkey_h;

    g_editor = vm_editor_create(
        VM_EDITOR_MULTILINE,
        editor_x,
        editor_y,
        editor_w,
        editor_h,
        (VMUWSTR)g_editor_buffer,
        EDIT_BYTES,
        VM_FALSE,
        g_layer
    );

    if (g_editor == 0) {
        vm_free(g_editor_buffer);
        g_editor_buffer = NULL;
        g_edit_mode = EDIT_NONE;

        set_status("Editor failed");
        render_screen();
        return;
    }

    vm_editor_set_multiline_text_font(
        g_editor,
        g_editor_font
    );

    vm_editor_set_bg_border_style(
        g_editor,
        VM_EDITOR_SINGLE_BORDER,
        0x0000,
        0x0000
    );

    vm_editor_set_margin(
        g_editor,
        0, 0, 0, 0
    );

    vm_editor_set_IME(
        g_editor,
        VM_INPUT_TYPE_SENTENCE,
        g_input_modes,
        VM_INPUT_MODE_MULTITAP_FIRST_UPPERCASE_ABC,
        editor_ime_cb
    );

    vm_editor_set_softkey(
        g_editor,
        (VMUWSTR)g_label_save,
        VM_LEFT_SOFTKEY,
        editor_save_cb
    );

    vm_editor_set_softkey(
        g_editor,
        (VMUWSTR)g_label_ok,
        VM_CENTER_SOFTKEY,
        editor_save_cb
    );

    vm_editor_set_softkey(
        g_editor,
        (VMUWSTR)g_label_back,
        VM_RIGHT_SOFTKEY,
        editor_back_cb
    );

    vm_editor_activate(g_editor, VM_FALSE);
    vm_editor_show(g_editor);
    vm_editor_redraw_ime_screen();
}

/* --------------------------------------------------
   Finish editor
   -------------------------------------------------- */

static void finish_item_editor(VMBOOL save)
{
    if (g_editor == 0)
        return;

vm_editor_redraw_ime_screen();

    if (save && g_editor_buffer) {

        vm_editor_get_text(
            g_editor,
            (VMUWSTR)g_editor_buffer,
            EDIT_BYTES
        );

        g_editor_buffer[MAX_ITEM_CHARS - 1] = 0;

        VMINT len =
            vm_wstrlen(g_editor_buffer);

        /* Remove trailing CR/LF */

        while (len > 0 &&
               (g_editor_buffer[len - 1] == '\r' ||
                g_editor_buffer[len - 1] == '\n'))
        {
            g_editor_buffer[--len] = 0;
        }

        /* Reject multiline names */

        VMBOOL valid = len > 0;

        for (VMINT i = 0; i < len; i++) {
            if (g_editor_buffer[i] == '\r' ||
                g_editor_buffer[i] == '\n' ||
                g_editor_buffer[i] == '|')
            {
                valid = VM_FALSE;
                break;
            }
        }

        if (!valid) {
            set_status("Invalid item name");
            return;
        }

        if (g_edit_mode == EDIT_NEW) {

            CheckItem* item = &g_items[g_count];

            vm_wstrncpy(
                item->name,
                g_editor_buffer,
                MAX_ITEM_CHARS - 1
            );

            item->name[MAX_ITEM_CHARS - 1] = 0;

            item->checked = VM_FALSE;

            g_selected = g_count;
            g_count++;

        } else if (g_edit_mode == EDIT_RENAME) {

            vm_wstrncpy(
                g_items[g_selected].name,
                g_editor_buffer,
                MAX_ITEM_CHARS - 1
            );

            g_items[g_selected].name[MAX_ITEM_CHARS - 1] = 0;
        }

        if (save_checklist() != 0)
            set_status("Save failed");
    }

    vm_editor_deactivate(g_editor);
    vm_editor_close(g_editor);

    g_editor = 0;
    g_editor_suspended = VM_FALSE;

    if (g_editor_buffer) {
        vm_free(g_editor_buffer);
        g_editor_buffer = NULL;
    }

    g_edit_mode = EDIT_NONE;
    g_ui = UI_BROWSER;

    update_scroll();
    render_screen();
}


/* --------------------------------------------------
   Options menu
   -------------------------------------------------- */

static void activate_menu_item(void)
{
    VMINT choice = g_menu_selected;

    g_ui = UI_BROWSER;

    switch (choice) {

    case 0:
        start_item_editor(EDIT_NEW);
        return;

    case 1:
        if (g_count > 0)
            start_item_editor(EDIT_RENAME);
        else
            set_status("No item selected");
        return;

    case 2:
        if (g_count > 0)
            g_ui = UI_DELETE_CONFIRM;
        else
            set_status("No item selected");
        break;
    }

    render_screen();
}


/* --------------------------------------------------
   Keyboard
   -------------------------------------------------- */

static void handle_key(
    VMINT event,
    VMINT keycode)
{
    if (g_editor != 0)
        return;

    if (event != VM_KEY_EVENT_DOWN &&
        event != VM_KEY_EVENT_REPEAT)
        return;

    /* Delete confirmation */

    if (g_ui == UI_DELETE_CONFIRM) {

        if (keycode == VM_KEY_OK ||
            keycode == VM_KEY_LEFT_SOFTKEY)
        {
            delete_selected();
        }
        else if (
            keycode == VM_KEY_RIGHT_SOFTKEY ||
            keycode == VM_KEY_BACK ||
            keycode == VM_KEY_CLEAR)
        {
            g_ui = UI_BROWSER;
            render_screen();
        }

        return;
    }

    /* Options menu */

    if (g_ui == UI_MENU) {

        if (keycode == VM_KEY_UP) {

            g_menu_selected =
                (g_menu_selected + 2) % 3;

        } else if (keycode == VM_KEY_DOWN) {

            g_menu_selected =
                (g_menu_selected + 1) % 3;

        } else if (
            keycode == VM_KEY_OK ||
            keycode == VM_KEY_LEFT_SOFTKEY)
        {
            activate_menu_item();
            return;

        } else if (
            keycode == VM_KEY_RIGHT_SOFTKEY ||
            keycode == VM_KEY_BACK ||
            keycode == VM_KEY_CLEAR)
        {
            g_ui = UI_BROWSER;
        }

        render_screen();
        return;
    }

    /* Browser */

    if (keycode == VM_KEY_LEFT_SOFTKEY) {

        g_menu_selected = 0;
        g_ui = UI_MENU;

        render_screen();
        return;
    }

    if (keycode == VM_KEY_RIGHT_SOFTKEY ||
        keycode == VM_KEY_BACK ||
        keycode == VM_KEY_CLEAR)
    {
        vm_exit_app();
        return;
    }

    if (keycode == VM_KEY_UP) {

        if (g_selected > 0)
            g_selected--;

    } else if (keycode == VM_KEY_DOWN) {

        if (g_selected < g_count - 1)
            g_selected++;

    } else if (keycode == VM_KEY_OK) {

        toggle_selected();
        return;
    }

    update_scroll();
    render_screen();
}


/* --------------------------------------------------
   System events
   -------------------------------------------------- */

static void handle_sysevt(
    VMINT message,
    VMINT param)
{
    (void)param;

    switch (message) {

    case VM_MSG_CREATE:
    {
        g_font_h = vm_graphic_get_character_height();

        if (g_font_h <= 0)
            g_font_h = 14;

        g_softkey_h = vm_editor_get_softkey_height();

        if (g_softkey_h <= 0)
            g_softkey_h = 24;

        g_header_h = g_softkey_h;
        g_footer_h = g_softkey_h;

//        vm_file_mkdir(g_folder);

        g_layer = vm_graphic_create_layer(0, 0, g_screen_w, g_screen_h, -1);

        if (g_layer < 0)
            return;

        vm_graphic_active_layer(g_layer);

        VMINT rc = load_checklist();

        if (rc == -1) {
            /* First startup: create empty file */
            save_checklist();
        }

        render_screen();
        break;
    }

    case VM_MSG_ACTIVE:

        if (g_editor != 0 && g_editor_suspended) {

            g_editor_suspended = VM_FALSE;

            vm_editor_activate(
                g_editor,
                VM_FALSE
            );

            vm_editor_show(g_editor);
            vm_editor_redraw_ime_screen();

        } else if (g_layer >= 0) {

            vm_graphic_active_layer(g_layer);

render_screen();

if (g_editor != 0) {
    vm_editor_show(g_editor);
    vm_editor_redraw_ime_screen();
}
        }

        break;

 case VM_MSG_PAINT:

    render_screen();

    if (g_editor != 0) {
        vm_editor_show(g_editor);
        vm_editor_redraw_ime_screen();
    }

    break;

    case VM_MSG_INACTIVE:

        if (g_editor != 0) {

            vm_editor_save(g_editor);
            vm_editor_deactivate(g_editor);

            g_editor_suspended = VM_TRUE;
        }

        break;

    case VM_MSG_QUIT:

        if (g_editor != 0) {

            vm_editor_deactivate(g_editor);
            vm_editor_close(g_editor);

            g_editor = 0;
        }

        if (g_editor_buffer) {

            vm_free(g_editor_buffer);
            g_editor_buffer = NULL;
        }

        if (g_layer >= 0) {

            vm_graphic_delete_layer(g_layer);
            g_layer = -1;
        }

        break;
    }
}


/* --------------------------------------------------
   Entry point
   -------------------------------------------------- */

void vm_main(void)
{
    g_screen_w =
        vm_graphic_get_screen_width();

    g_screen_h =
        vm_graphic_get_screen_height();

    create_default_path();

    ascii_to_wide(
        g_label_save,
        sizeof(g_label_save),
        "Save"
    );

    ascii_to_wide(
        g_label_ok,
        sizeof(g_label_ok),
        "OK"
    );

    ascii_to_wide(
        g_label_back,
        sizeof(g_label_back),
        "Back"
    );

    vm_reg_sysevt_callback(handle_sysevt);
    vm_reg_keyboard_callback(handle_key);
}

/*
 * pc-x11-kill TITLE CLASS: ends the X11 app that owns a window with that title and WM_CLASS, the way a
 * window manager does for an app that does not answer a close: SIGTERM to its _NET_WM_PID, SIGKILL after 2 s.
 * PcWayland runs it in the container when "Close app" is chosen for a hung X11 window (the Wayland client of
 * such a window is xwayland-satellite, which must stay). Exit status 0 when an app was ended.
 */
#define _GNU_SOURCE
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <xcb/xcb.h>

#define GRACE_MS 2000

/* pidfd_open and pidfd_send_signal by number: older C libraries have no wrappers. */
#ifndef __NR_pidfd_send_signal
#define __NR_pidfd_send_signal 424
#endif
#ifndef __NR_pidfd_open
#define __NR_pidfd_open 434
#endif

static xcb_atom_t find_atom(xcb_connection_t *c, const char *name)
{
	xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, strlen(name), name), NULL);
	xcb_atom_t atom = r ? r->atom : XCB_ATOM_NONE;
	free(r);
	return atom;
}

/* The property's bytes (not null terminated), or NULL; the caller frees *reply. */
static const void *read_property(xcb_connection_t *c, xcb_window_t w, xcb_atom_t property, xcb_get_property_reply_t **reply, int *len)
{
	*reply = xcb_get_property_reply(c, xcb_get_property(c, 0, w, property, XCB_ATOM_ANY, 0, 1024), NULL);
	if (!*reply || !(*len = xcb_get_property_value_length(*reply)))
		return NULL;
	return xcb_get_property_value(*reply);
}

static int has_text(xcb_connection_t *c, xcb_window_t w, xcb_atom_t property, const char *want)
{
	xcb_get_property_reply_t *reply;
	int len = 0;
	const char *value = read_property(c, w, property, &reply, &len);
	int is_equal = value && (size_t)len == strlen(want) && !memcmp(value, want, len);
	free(reply);
	return is_equal;
}

/* WM_CLASS is "instance\0class\0": either matches. */
static int has_class(xcb_connection_t *c, xcb_window_t w, const char *want)
{
	xcb_get_property_reply_t *reply;
	int len = 0;
	const char *value = read_property(c, w, XCB_ATOM_WM_CLASS, &reply, &len);
	int is_equal = 0;
	for (int i = 0; value && i < len; i += (int)strlen(value + i) + 1)
		is_equal |= !strcmp(value + i, want);
	free(reply);
	return is_equal;
}

static int read_pid(xcb_connection_t *c, xcb_window_t w, xcb_atom_t pid_atom)
{
	xcb_get_property_reply_t *reply;
	int len = 0, pid = 0;
	const void *value = read_property(c, w, pid_atom, &reply, &len);
	if (value && len >= 4)
		pid = (int)*(const unsigned *)value;
	free(reply);
	return pid;
}

static int is_server(int pid)
{
	char path[64], comm[32] = "";
	snprintf(path, sizeof path, "/proc/%d/comm", pid);
	FILE *f = fopen(path, "r");
	if (f) {
		if (!fgets(comm, sizeof comm, f))
			comm[0] = 0;
		fclose(f);
	}
	return !strncmp(comm, "xwayland-satell", 15) || !strncmp(comm, "Xwayland", 8);
}

/*
 * SIGTERM, then SIGKILL after the grace, through a pidfd: the process is the one it was opened as even when its pid
 * is reused meanwhile. The pidfd is opened before the name is read and the process must still be alive after, so
 * the name is of the process the pidfd refers to. Returns 0 when the app was ended.
 */
static int end_process(int pid)
{
	int handle = (int)syscall(__NR_pidfd_open, pid, 0);
	if (handle < 0)
		return 1;
	if (is_server(pid) || syscall(__NR_pidfd_send_signal, handle, 0, NULL, 0)) {
		close(handle);
		return 1;
	}
	syscall(__NR_pidfd_send_signal, handle, SIGTERM, NULL, 0);
	struct pollfd p = { .fd = handle, .events = POLLIN };
	if (poll(&p, 1, GRACE_MS) <= 0)
		syscall(__NR_pidfd_send_signal, handle, SIGKILL, NULL, 0);
	close(handle);
	return 0;
}

struct target {
	const char *title, *klass;
	xcb_atom_t name, utf8, pid;
};

/* The pid of the window or, one level down, of its children; 0 when none matches. */
static int find_pid(xcb_connection_t *c, xcb_window_t w, const struct target *t, int depth)
{
	int is_match = (!*t->title || has_text(c, w, t->name, t->title) || has_text(c, w, XCB_ATOM_WM_NAME, t->title)) &&
		       has_class(c, w, t->klass);
	int pid = is_match ? read_pid(c, w, t->pid) : 0;
	if (pid > 1 && !is_server(pid))
		return pid;
	if (!depth)
		return 0;
	xcb_query_tree_reply_t *tree = xcb_query_tree_reply(c, xcb_query_tree(c, w), NULL);
	if (!tree)
		return 0;
	xcb_window_t *children = xcb_query_tree_children(tree);
	for (int i = 0; i < xcb_query_tree_children_length(tree) && !pid; i++)
		pid = find_pid(c, children[i], t, depth - 1);
	free(tree);
	return pid > 1 ? pid : 0;
}

int main(int argc, char **argv)
{
	if (argc != 3)
		return 2;
	xcb_connection_t *c = xcb_connect(NULL, NULL);
	if (xcb_connection_has_error(c))
		return 1;
	struct target t = { argv[1], argv[2], find_atom(c, "_NET_WM_NAME"), find_atom(c, "UTF8_STRING"), find_atom(c, "_NET_WM_PID") };
	xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(c)).data->root;
	int pid = find_pid(c, root, &t, 2);
	xcb_disconnect(c);
	if (pid <= 1)
		return 1;
	return end_process(pid);
}

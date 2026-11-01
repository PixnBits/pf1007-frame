#ifndef PF_FBDEV_TEST_H
#define PF_FBDEV_TEST_H

/* Host test entry for platform/fbdev_main.c. Production keeps int main.
   The spies count framebuffer and input opens. Under PF_TEST those opens
   return before the device node is touched. */

int pf_fbdev_main(int argc, char **argv);
void pf_fbdev_test_reset(void);
int pf_fbdev_test_fb_opens(void);
int pf_fbdev_test_input_opens(void);

#endif

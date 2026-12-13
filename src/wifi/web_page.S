/* The web page, wifi/web_page.html, in APP.BIN as web_page[] ..
 * web_page_end[] (web.c). The Makefile rebuilds this when it changes. */
    .section .rodata.web_page, "a"
    .global web_page, web_page_end
web_page:
    .incbin "wifi/web_page.html"
web_page_end:

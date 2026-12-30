"""Track the HTML file read by the assembler's .incbin in PlatformIO builds."""
Import("env")  # Provided by SCons
env.Depends("$BUILD_DIR/src/web/admin_html.S.o", "$PROJECT_DIR/src/web/admin.html")

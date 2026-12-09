# Roll two dice 5 times. Copy the "code" folder onto the SD card,
# then open it in Studio > Code Lab > Python.
for i in range(5):
    a = randint(1, 6)
    b = randint(1, 6)
    print("Roll", i + 1, ":", a, "+", b, "=", a + b)
    if a == b:
        print("  Double!")
        beep(880, 150)

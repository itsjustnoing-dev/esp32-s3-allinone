# Squares in every color, turning a bit each time
for i in range(18):
    color(i)
    for side in range(4):
        forward(70)
        right(90)
    right(20)

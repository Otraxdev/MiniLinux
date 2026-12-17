# quote - a proverb or saying to start the day (traditional, public domain). MiniLinux package.
import random

QUOTES = (
    "Measure twice, cut once.",
    "A journey of a thousand miles begins with a single step.",
    "Rome was not built in a day.",
    "Many hands make light work.",
    "Practice makes perfect.",
    "The early bird catches the worm.",
    "Slow and steady wins the race.",
    "Where there is a will, there is a way.",
    "Actions speak louder than words.",
    "Little strokes fell great oaks.",
    "Better late than never.",
    "Necessity is the mother of invention.",
    "Knowledge is power.",
    "Do not put all your eggs in one basket.",
    "Every cloud has a silver lining.",
    "Fortune favours the bold.",
    "Two heads are better than one.",
    "A watched pot never boils.",
    "Look before you leap.",
    "Still waters run deep.",
    "If at first you do not succeed, try, try again.",
    "The pen is mightier than the sword.",
    "When in doubt, reboot.",
    "Read the error message twice before searching for it.",
    "Back up your files before you need to.",
)

print(random.choice(QUOTES))

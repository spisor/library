int numbers[10] = {1};
static char text[13] = "some text";
const char *say(int at) { return numbers[at % 10] ? text : "a literal"; }

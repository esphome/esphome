import esphome.config_validation as cv

CODEOWNERS = ["@DT-art1", "@bdraco"]
DOMAIN = "camera"


def whole_framerate(value: float) -> int:
    """Cameras that set their frame rate in whole frames per second."""
    if value != int(value):
        raise cv.Invalid("framerate must be a whole number of fps")
    return int(value)


# framerate of a camera that captures at a whole number of frames per second
WHOLE_FRAMERATE_SCHEMA = cv.All(cv.framerate, cv.Range(min=1, max=60), whole_framerate)
# idle_framerate: how often to take a picture while nobody asks for one; 0 for never
IDLE_FRAMERATE_SCHEMA = cv.All(cv.framerate, cv.Range(min=0, max=1))


def idle_update_interval(idle_framerate: float) -> int:
    """The interval in ms for idle_framerate, or 0 to take no pictures while idle."""
    return int(1000 / idle_framerate) if idle_framerate else 0

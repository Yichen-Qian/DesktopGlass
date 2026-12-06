namespace DesktopGlass;

internal sealed class SurfaceToneTracker
{
    private const float InitialThreshold = .19f, DarkThreshold = .22f, LightThreshold = .17f;
    private const int HoldMilliseconds = 120, MaximumSampleGap = 500;
    private TextTone tone;
    private long firstCrossing, lastCrossing;
    private int samples;

    public TextTone Observe(float? luminance, long now)
    {
        if (luminance is not float value)
        {
            samples = 0;
            return tone;
        }
        if (tone == TextTone.Auto) tone = value >= InitialThreshold ? TextTone.Dark : TextTone.Light;
        var towardOtherTone = tone == TextTone.Light ? value >= DarkThreshold : value <= LightThreshold;
        if (!towardOtherTone) samples = 0;
        else
        {
            if (samples == 0 || now - lastCrossing > MaximumSampleGap)
            {
                firstCrossing = now;
                samples = 0;
            }
            lastCrossing = now;
            if (++samples >= 2 && now - firstCrossing >= HoldMilliseconds)
            {
                tone = tone == TextTone.Light ? TextTone.Dark : TextTone.Light;
                samples = 0;
            }
        }
        return tone;
    }
}

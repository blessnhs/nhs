using Google.Protobuf;
using System.Reflection;
using OMOK.Network;

namespace OMOK;

public static partial class Packet
{
    static readonly Dictionary<int, Action<byte[]>> s_handlers = new();
    static readonly Dictionary<Type, int> s_ids = new();
    static readonly object s_lock = new();

    static Packet()
    {
        RegisterAll();
    }

    static int IdOf(Type t, IMessage sample)
    {
        lock (s_lock)
        {
            if (s_ids.TryGetValue(t, out int id))
                return id;
            PropertyInfo? p = t.GetProperty("Id");
            if (p == null)
                throw new InvalidOperationException(t.Name + " has no Id property");
            id = Convert.ToInt32(p.GetValue(sample));
            s_ids[t] = id;
            return id;
        }
    }

    public static void On<T>(Action<T> handler) where T : IMessage<T>, new()
    {
        var parser = new MessageParser<T>(() => new T());
        int id = IdOf(typeof(T), new T());
        s_handlers[id] = data => handler(parser.ParseFrom(data));
    }

    public static bool Dispatch(CompletePacket p)
    {
        if (!s_handlers.TryGetValue(p.Protocol, out var h))
            return false;
        h(p.Data);
        return true;
    }

    public static bool Send<T>(T msg) where T : IMessage<T>
    {
        var c = NetProcess.client;
        if (c == null || c.socket == null || !c.socket.Connected)
            return false;
        byte[] bytes = msg.ToByteArray();
        return c.WritePacket(IdOf(typeof(T), msg), bytes, bytes.Length);
    }
}

// ============================================================================
// BIỂU ĐỒ ĐƯỜNG LỊCH SỬ CẢM BIẾN (RECHARTS) - TỰ NGẮT ĐOẠN KHI MẤT MẪU > 20 GIÂY
// ============================================================================
import { CartesianGrid, Line, LineChart, ResponsiveContainer, Tooltip, XAxis, YAxis } from "recharts";
import { sampleTime, valueFormat } from "./sensors";
import type { Metric, SensorReading } from "./sensors";

const axisTime = new Intl.DateTimeFormat("vi-VN", { hour: "2-digit", minute: "2-digit" });

function historyPoints(readings: SensorReading[], metric: Metric) {
  const points: { timestamp: number; value: number | null }[] = [];
  let previous: SensorReading | undefined;
  for (const reading of readings) {
    if (previous && reading.timestamp - previous.timestamp > 20) {
      points.push({ timestamp: (previous.timestamp + reading.timestamp) / 2, value: null });
    }
    points.push({ timestamp: reading.timestamp, value: reading[metric] });
    previous = reading;
  }
  return points;
}

type Props = {
  samples: SensorReading[];
  metric: { id: Metric; label: string; unit: string; color: string };
  start: number;
  end: number;
};

export default function SensorHistoryChart({ samples, metric, start, end }: Props) {
  const points = historyPoints(samples, metric.id);
  return (
    <ResponsiveContainer width="100%" height="100%" minWidth={0} initialDimension={{ width: 280, height: 220 }}>
      <LineChart data={points} margin={{ top: 12, right: 14, bottom: 4, left: 0 }}>
        <CartesianGrid vertical={false} stroke="#314254" strokeDasharray="3 4" />
        <XAxis
          dataKey="timestamp" type="number" domain={[start, end]}
          tickFormatter={(value) => axisTime.format(value * 1000)}
          tick={{ fill: "#a9bac8", fontSize: 11 }} tickMargin={8} tickCount={4}
          minTickGap={14} axisLine={{ stroke: "#405364" }} allowDataOverflow
        />
        <YAxis
          domain={["auto", "auto"]} tickFormatter={(value) => valueFormat.format(value)}
          tick={{ fill: "#a9bac8", fontSize: 11 }} tickLine={false} axisLine={false}
          tickMargin={5} width={42} tickCount={5}
        />
        <Tooltip
          labelFormatter={(value) => sampleTime.format(Number(value) * 1000)}
          formatter={(value) => [`${valueFormat.format(Number(value))} ${metric.unit}`, metric.label]}
          contentStyle={{ background: "#14212c", borderColor: "#405364", borderRadius: 8 }}
        />
        <Line
          dataKey="value" stroke={metric.color} strokeWidth={2}
          dot={samples.length <= 20 || points.length > samples.length ? { r: 2, fill: metric.color } : false}
          activeDot={{ r: 4 }} isAnimationActive={false} connectNulls={false}
        />
      </LineChart>
    </ResponsiveContainer>
  );
}

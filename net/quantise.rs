use acyclib::device::tensor::rng;
use bullet_lib::{
    game::inputs::Chess768hm,
    nn::{InitSettings, Shape, optimiser::AdamW},
    trainer::save::SavedFormat,
    value::ValueTrainerBuilder,
};

fn main() {
    const CPU_THREADS: usize = 16;
    const LOSS_POW: f32 = 2.6;

    const ACC_NEURONS: usize = 1024;
    const UNIT_SIZE: usize = 2;
    const ACC_UNITS: usize = ACC_NEURONS / UNIT_SIZE; // number of double neuron activation units
    const VECTOR_LANES: usize = 16;

    const QW0: f32 = 1024.0; // seems safe and large enough for 16-bit accumulator
    const WDL: f32 = 400.0;  // implicit output conversion 1.0 = 400 centipawns
    const QW1: f32 = 32.0 * WDL; // 2^5 * WDL

    let mut trainer = ValueTrainerBuilder::default().use_threads(CPU_THREADS/2)
        .optimiser(AdamW).loss_fn(|output, target| output.sigmoid().power_error(target, LOSS_POW))
        .save_format(&[
            SavedFormat::id("l0xw").transform(|store, inputs_x| {
                let mut outputs = vec![0.0; 768*ACC_NEURONS];
                let inputs_y = &store.get("l0yw").values;
                let engine: [usize; 6] = [4, 3, 2, 1, 0, 5]; // pnbrqk -> qrbnpk

                for side in 0..2 {
                    for piece in 0..6 {
                        for square in 0..64 {
                            let units_fi = (side*6*64 + piece*64 + square) * ACC_UNITS;

                            // pnbrqk -> qrbnpk; A1 = 0 -> H8 = 0
                            let to_fi = (engine[piece]*128 + side*64 + (square^63)) * ACC_NEURONS;

                            for i in 0..ACC_UNITS {
                                let n = i / VECTOR_LANES;
                                let lane = i % VECTOR_LANES;

                                // SignalX -> u = 0
                                let to_x = (n*UNIT_SIZE + 0) * VECTOR_LANES + lane;
                                outputs[to_fi + to_x] = inputs_x[units_fi + i];

                                // SignalY -> u = 1
                                let to_y = (n*UNIT_SIZE + 1) * VECTOR_LANES + lane;
                                outputs[to_fi + to_y] = inputs_y[units_fi + i];
                            }
                        }
                    }
                }
                outputs
            }).quantise::<i16>(QW0),

            SavedFormat::id("l1w").transform(|_, inputs| {
                let mut outputs = vec![0.0; 2*ACC_NEURONS];
                for side in 0..2 {
                    let side_offset = side * ACC_NEURONS;

                    for u in 0..UNIT_SIZE {
                        let from = side_offset + u*ACC_UNITS;

                        for i in 0..ACC_UNITS {
                            let n = i / VECTOR_LANES; // AccIndex
                            let lane = i % VECTOR_LANES;
                            let to = side_offset + (n*UNIT_SIZE + u) * VECTOR_LANES + lane;

                            outputs[to] = inputs[from + i];
                        }
                    }
                }
                outputs
            }).quantise::<i16>(QW1),
        ])
        .inputs(Chess768hm).dual_perspective()
        .build(|builder, my_inputs, op_inputs| {
            let q0 = 1.0 / 32.0;
            let mut w0x = rng::vec_f32(768*ACC_UNITS, 0.0, q0, true);
            let mut w0y = rng::vec_f32(768*ACC_UNITS, 0.0, q0 / 2.0, true);
            {
                for side in 0..2 {
                    let piece = 5; // King
                    for square in 0..64 {
                        let fi = (side*6*64 + piece*64 + square) * ACC_UNITS;
                        // embed bias into both kings squares weights
                        // actual full bias is 2*q0
                        for i in 0..ACC_UNITS {
                            w0x[fi + i] += q0;
                            w0y[fi + i] += q0 / 2.0;
                        }
                    }
                }
            }
            let l0xw = builder.new_weights("l0xw", Shape::new(ACC_UNITS, 768), InitSettings::Vector { vector: w0x });
            let l0yw = builder.new_weights("l0yw", Shape::new(ACC_UNITS, 768), InitSettings::Vector { vector: w0y });

            let mut l1w_init = vec![0.0; 2*ACC_NEURONS];
            {
                let w1 = 1.0 / 32.0;
                let signs = [(w1, w1), (w1, -w1), (-w1, w1), (-w1, -w1)];

                for i in 0..ACC_UNITS {
                    let (wa, wb) = signs[i % 4];
                    l1w_init[i] = wa;
                    l1w_init[i + ACC_UNITS] = wb;
                }

                // my/op antisymmetry
                for i in 0..ACC_NEURONS {
                    l1w_init[i + ACC_NEURONS] = -l1w_init[i];
                }
            }
            let l1w = builder.new_weights("l1w", Shape::new(1, 2*ACC_NEURONS), InitSettings::Vector { vector: l1w_init });

            let rxm = l0xw.matmul(my_inputs).relu();
            let rxo = l0xw.matmul(op_inputs).relu();
            let rym = l0yw.matmul(my_inputs).relu();
            let ryo = l0yw.matmul(op_inputs).relu();
            let ram = rxm - rym;
            let rao = rxo - ryo;
            let qam = ram.sqrrelu();
            let qao = rao.sqrrelu();
            let qbm = (-ram).sqrrelu();
            let qbo = (-rao).sqrrelu();
            let qm = qam.concat(qbm);
            let qo = qao.concat(qbo);

            // A*r(rx-ry)^2 + B*r(ry-rx)^2
            l1w.matmul(qm.concat(qo))
        });

    trainer.load_from_checkpoint("checkpoints/b-70/");
    trainer.save_to_checkpoint("quantised/");
}
